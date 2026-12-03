#include "at1_sequence_source.hpp"
#include "at1_sequence_player.hpp"
#include "iop.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace ps2::at1_sequence_source {
namespace {

using namespace iop::at1_ezmidi;

constexpr std::uint32_t loaded_effect_banks = 0xc40520;
constexpr std::uint32_t attached_effect_instruments = 0xa7d870;
constexpr std::uint32_t attached_effect_sequences = 0xa7d860;
constexpr std::uint32_t environment_ids = 0xa7d8a0;
constexpr std::uint32_t environment_sequences = 0xa7d8d0;
constexpr std::uint32_t loaded_bgm_banks = 0xc40510;
constexpr std::uint32_t prepared_bgm = 0xa7d7a0;
constexpr std::uint32_t bgm_fade_left = 0xa7d7d0;
constexpr std::uint32_t bgm_fade_total = 0xa7d7e0;
constexpr std::uint32_t playing_bgm = 0xa7d7c0;
constexpr std::uint32_t select_bgm = 30084;
constexpr std::uint32_t bgm_playing_flag = 30088;
constexpr unsigned first_effect_port = 4;
constexpr unsigned first_direct_port = 8;
constexpr unsigned sequenced_bgm = 0;
constexpr unsigned bgm_descriptors = 100;
constexpr unsigned environment_port = 2;

Player player;

struct PendingNote {
    std::uint32_t handle{}, program{}, key{}, gain{}, pan{};
    bool waiting{};

    void state(ps2::state::Stream &stream) {
        stream.pod(handle);
        stream.pod(program);
        stream.pod(key);
        stream.pod(gain);
        stream.pod(pan);
        stream.pod(waiting);
    }
};

std::array<PendingNote, 4> queued_notes;

constexpr bool environment_exists(unsigned id) { return id < 33; }
constexpr unsigned environment_bank(unsigned id) {
    if (id < 19) return 6 + id;
    if (id < 30) return 9 + id;
    return 25 + id - 30;
}

struct InstrumentSource { unsigned bank, slot; };

constexpr InstrumentSource effect_bank(unsigned id) {
    constexpr std::array<InstrumentSource, 4> banks{{{5, 0}, {1, 2}, {3, 1}, {4, 3}}};
    if (id < banks.size()) return banks[id];
    return {environment_exists(id - banks.size()) ? environment_bank(id - banks.size()) : no_bank, 2};
}

constexpr std::array<unsigned, 6> effect_sequences{{5, 1, 3, 4, 24, 38}};

struct EffectSource {
    unsigned first, count, instrument, sequence, group;
};

constexpr std::array<EffectSource, 7> effects{{
    {0, 11, 0, 0, 0}, {11, 24, 3, 3, 0}, {35, 11, 3, 3, 1}, {46, 81, 2, 2, 0},
    {127, 36, 1, 1, 0}, {163, 13, 22, 4, 0}, {176, 6, 33, 5, 0},
}};

const EffectSource *find_effect(unsigned id) {
    for (const auto &row : effects)
        if (id - row.first < row.count) return &row;
    return nullptr;
}

void result(Cpu &c, int value) { set32(c.r[2], static_cast<std::uint32_t>(value)); }

bool load_effect_bank(unsigned id) {
    const auto source = effect_bank(id);
    if (source.bank == no_bank) return false;
    const auto at = loaded_effect_banks + source.slot * 4;
    const auto old_id = ld32(at);
    if (old_id == id) return false;
    player.preload(source.bank);
    if (old_id != -1u) {
        const auto effect_port = first_effect_port + source.slot;
        const auto note_port = first_direct_port + source.slot;
        player.stop_effect(effect_port, false);
        player.release_port_notes(effect_port);
        player.release_port_notes(note_port);
        queued_notes[source.slot].waiting = false;
        const auto environment = environment_ids + 4 * environment_port;
        if (old_id >= 4 && ld32(environment) == old_id - 4) {
            player.stop_midi(environment_port, false);
            player.release_port_notes(environment_port);
            st32(environment, -1u);
        }
    }
    // The remaining native/EE caller reads this authored readiness flag on unload.
    st32(at, id);
    return true;
}

bool attach_effect_bank(unsigned id, unsigned port) {
    const auto source = effect_bank(id);
    if (source.bank == no_bank || port >= 12) return false;
    const auto at = attached_effect_instruments + port * 4;
    if (ld32(at) == id && player.port(port).instrument == source.bank) return false;
    player.instrument(port, source.bank);
    st32(at, id);
    return true;
}

bool prepare(const EffectSource &event) {
    const auto instrument = effect_bank(event.instrument);
    const auto port = first_effect_port + instrument.slot;
    load_effect_bank(event.instrument);
    attach_effect_bank(event.instrument, port);
    const auto at = attached_effect_sequences + instrument.slot * 4;
    if (ld32(at) == event.sequence) return false;
    player.bind_effect(port, effect_sequences[event.sequence]);
    st32(at, event.sequence);
    return true;
}

void set_effect_controls(unsigned port, unsigned gain, unsigned pan, int speed_q12) {
    auto &source = player.port(port);
    source.effect_gain = std::min(gain, 127u);
    source.effect_pan = std::min(pan, 127u);
    source.effect_speed = std::clamp(std::int64_t(speed_q12) * 1000 / 4096,
                                    std::int64_t(1), std::int64_t(65535));
}

bool load_bgm_bank(unsigned id) {
    if (id != sequenced_bgm || ld32(loaded_bgm_banks) == id) return false;
    player.preload(sequenced_bgm);
    st32(loaded_bgm_banks, id);
    return true;
}

bool bind_bgm_instruments(unsigned id, unsigned port) {
    if (id != sequenced_bgm || port != 0 || player.port(0).instrument == sequenced_bgm)
        return false;
    player.instrument(port, sequenced_bgm);
    return true;
}

void prepare_bgm_id(Cpu &c, unsigned id) {
    if (id >= bgm_descriptors) return;
    if (id == sequenced_bgm) {
        load_bgm_bank(id);
        bind_bgm_instruments(id, 0);
        player.bind_midi(0, sequenced_bgm);
    } else {
        // The retail archive has no sequenced sound assets for these descriptors.
        player.bind_midi(0, no_bank);
    }
    st32(prepared_bgm, id);
    st32(0x58f788 + 28 * id + 24, 0);
    st32(c.r[28].w[0] - select_bgm, id);
}

void start_note(unsigned port, const PendingNote &note) {
    player.play_note(port, note.handle, note.program, note.key, note.gain, note.pan, iop::cycles());
}

void connect_audio() {
    iop::spu2::set_native_sequence_input([](auto cycles, auto output, auto frames) {
        player.render(cycles, output, frames);
    });
}

PendingNote note_request(std::uint32_t packet) {
    return {ld32(packet) & 255, ld32(packet + 8), ld32(packet + 12),
            ld32(packet + 16), ld32(packet + 20), true};
}

}

void reset() {
    player.reset(iop::cycles());
    queued_notes = {};
}

void initialize() {
    reset();
    connect_audio();
}

void source_state(ps2::state::Stream &stream) {
    stream.tag("game-sampled-sequences");
    player.state(stream);
    for (auto &note : queued_notes) note.state(stream);
    if (stream.loading()) connect_audio();
}

void initialize_bgm(Cpu &c) {
    for (unsigned port = 0; port < 4; ++port) {
        st32(loaded_bgm_banks + 4 * port, -1u);
        st32(prepared_bgm + 4 * port, -1u);
        st32(playing_bgm + 4 * port, 0u);
        st32(0xa7d7b0 + 4 * port, port ? 50u : 60u);
        st32(bgm_fade_left + 4 * port, 0u);
        st32(bgm_fade_total + 4 * port, 0u);
    }
    st32(c.r[28].w[0] - select_bgm, -1u);
}

void initialize_effects(Cpu &c) {
    for (unsigned slot = 0; slot < 4; ++slot) {
        st32(loaded_effect_banks + 4 * slot, -1u);
        st32(attached_effect_sequences + 4 * slot, -1u);
    }
    for (unsigned port = 0; port < 12; ++port) {
        st32(attached_effect_instruments + 4 * port, -1u);
        st32(environment_ids + 4 * port, -1u);
        st32(environment_sequences + 4 * port, -1u);
    }
    st32(c.r[28].w[0] - 29356, 0);
    for (unsigned i = 0; i < 32; ++i) st32(0xa7da80 + 4 * i, -1u);
    for (unsigned i = 0; i < 100; ++i) st32(0xc40568 + 4 * i, -1u);
    st32(c.r[28].w[0] - 29352, 0);
    for (unsigned i = 0; i < 256; ++i) st16(0xa7db00 + 8 * i, 0xffff);
    for (unsigned i = 0; i < 53; ++i) st8(0xc40530 + i, 0);
}

void load_effect_instruments(Cpu &c) { result(c, load_effect_bank(c.r[4].w[0])); }

void attach_effect_instruments(Cpu &c) {
    result(c, attach_effect_bank(c.r[4].w[0], c.r[5].w[0]));
}

void prepare_effect(Cpu &c) {
    const auto *event = find_effect(c.r[4].w[0]);
    result(c, event && prepare(*event));
}

void play_effect(Cpu &c) {
    const auto id = c.r[4].w[0];
    const auto *event = find_effect(id);
    if (!event) {
        result(c, -1);
        return;
    }
    prepare(*event);
    const auto port = first_effect_port + effect_bank(event->instrument).slot;
    player.port(port).voice_limit = 16;
    player.port(port).priority = 16;
    const auto now = iop::cycles();
    player.set_group_gain_at(port, (ld32(c.r[28].w[0] - 29360) << 8) / 100, now);
    set_effect_controls(port, c.r[5].w[0], c.r[6].w[0], c.r[7].sw[0]);
    result(c, player.play_effect(port, event->group, id - event->first, now));
}

void stop_effect(Cpu &c) {
    const auto *event = find_effect(c.r[4].w[0]);
    if (event) player.stop_effect(first_effect_port + effect_bank(event->instrument).slot, c.r[5].w[0], false);
    result(c, event ? 0 : -1);
}

void set_effect_parameters(Cpu &c) {
    const auto *event = find_effect(c.r[4].w[0]);
    if (event) set_effect_controls(first_effect_port + effect_bank(event->instrument).slot,
                                    c.r[5].w[0], c.r[6].w[0], c.r[7].sw[0]);
    result(c, event ? 0 : -1);
}

void preload_effect(Cpu &c) {
    if (c.r[4].w[0] < effect_sequences.size()) player.preload(effect_sequences[c.r[4].w[0]]);
}

void preload_environment(Cpu &c) {
    if (environment_exists(c.r[4].w[0])) player.preload(environment_bank(c.r[4].w[0]));
}

void attach_environment_music(Cpu &c) {
    const auto id = c.r[4].w[0];
    if (!environment_exists(id)) {
        result(c, 0);
        return;
    }
    if (ld32(environment_ids + 4 * environment_port) != -1u)
        player.stop_midi(environment_port, false);
    load_effect_bank(4 + id);
    attach_effect_bank(4 + id, environment_port);
    const auto at = environment_sequences + 4 * environment_port;
    const bool changed = ld32(at) != id;
    if (changed) {
        player.bind_midi(environment_port, environment_bank(id));
        st32(at, id);
    }
    result(c, changed);
}

void omit_sequence_module(Cpu &c) {
    const auto slot = c.r[4].w[0];
    st32(0xa7d440 + 4 * slot, -1u);
    st32(0xa7d478 + 4 * slot, 0u);
    result(c, 0);
    c.pc = c.r[31].w[0];
}

void load_bgm_instruments(Cpu &c) { result(c, load_bgm_bank(c.r[4].w[0])); }

void attach_bgm_instruments(Cpu &c) {
    result(c, bind_bgm_instruments(c.r[4].w[0], c.r[5].w[0]));
}

void prepare_bgm(Cpu &c) { prepare_bgm_id(c, c.r[4].w[0]); }

void play_bgm(Cpu &c) {
    const auto id = c.r[4].w[0];
    if (id >= bgm_descriptors) {
        result(c, -2);
        return;
    }
    if (ld32(c.r[28].w[0] - select_bgm) == id && ld32(c.r[28].w[0] - bgm_playing_flag) == 1) {
        result(c, -1);
        return;
    }
    if (ld32(playing_bgm)) {
        player.release_port_notes_at(0, iop::cycles());
        st32(c.r[28].w[0] - 30072, 0);
        st32(c.r[28].w[0] - 30068, 0);
        st32(bgm_fade_left, 0);
        st32(bgm_fade_total, 0);
    }
    player.stop_midi_at(0, iop::cycles());
    prepare_bgm_id(c, id);
    if (id == sequenced_bgm) player.play_midi(0, iop::cycles());
    st32(c.r[28].w[0] - bgm_playing_flag, 1);
    st32(playing_bgm, 1);
    result(c, 0);
}

void bind_current_bgm(Cpu &c) {
    prepare_bgm_id(c, c.r[18].w[0]);
    set32(c.r[30], 1);
    st32(c.r[28].w[0] - 30080, 1);
}

void publish_movie_reverb() {
    // Movie entry has read both wet levels through sdrdrv. libsd cannot report
    // the mode that the native sequencer installed directly in the mixer.
    constexpr unsigned saved_movie_effect_mode = 0xa7ebc4;
    if (iop::spu2::sequence_studio_reverb(0)) st32(saved_movie_effect_mode, 4);
}

void command(Cpu &c) {
    const auto opcode = c.r[4].w[0];
    const auto port = opcode & 15u;
    const auto arg = c.r[5].w[0];
    auto &source = player.port(port);
    int status = 0;
    switch (opcode & 0xfff0u) {
    case 0x0000:
        if (arg || !player.play_midi(port, iop::cycles())) status = -1;
        break;
    case 0x0020:
        player.stop_midi_at(port, iop::cycles());
        break;
    case 0x0040:
        // The remaining restart caller selects the already prepared BGM.
        if (port == 0) player.bind_midi(0, ld32(prepared_bgm) == sequenced_bgm ? sequenced_bgm : no_bank);
        else status = -1;
        break;
    case 0x00a0:
        source.voice_limit = arg & 255u;
        source.priority = (arg >> 8) & 255u;
        break;
    case 0x00b0:
        player.set_group_gain_at(port, arg & 0xffff, iop::cycles());
        break;
    case 0x00d0:
        player.release_port_notes_at(port, iop::cycles());
        break;
    case 0x0130:
        player.set_midi_channel_gain_at(port, (arg >> 16) & 255, arg & 255, iop::cycles());
        break;
    case 0x0220:
        player.stop_effect(port + first_effect_port, arg, false);
        break;
    case 0x1300: {
        auto &queued = queued_notes.at(port);
        if (queued.waiting) start_note(port + first_direct_port, queued);
        queued.waiting = false;
        start_note(port + first_direct_port, note_request(arg));
        break;
    }
    case 0x1310:
        player.stop_note(port + first_direct_port, ld32(arg) & 255,
                         ld32(arg + 8), ld32(arg + 12), iop::cycles());
        break;
    case 0x1320: {
        const auto note = note_request(arg);
        player.move_note(port + first_direct_port, note.handle, note.program, note.key, note.gain, note.pan,
                         ld32(arg + 28), ld32(arg + 32), iop::cycles());
        break;
    }
    case 0x1330:
        queued_notes.at(port) = note_request(arg);
        break;
    case 0x8110:
        break; // This retail library opcode returns zero without an action.
    case 0x8230: {
        const auto effect_port = port + first_effect_port;
        status = arg >= effect_slots || !(player.port(effect_port).loaded_effects & (1u << arg))
            ? -1 : !player.effect_running(effect_port, arg);
        break;
    }
    default:
        throw std::runtime_error("Unmigrated retail EzMIDI command " + std::to_string(opcode));
    }
    result(c, status);
}

}
