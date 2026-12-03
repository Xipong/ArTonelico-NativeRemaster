#pragma once

#include "at1_ezmidi_sequence.hpp"
#include "at1_sequence_time.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace ps2::iop::at1_ezmidi {

struct EffectPlayback {
    SequenceTime time;
    std::uint32_t group{}, track{}, cursor{}, tick{};
    std::uint64_t tick_cost{};
    bool active{};

    template <class Stream>
    void state(Stream &stream) {
        time.state(stream);
        stream.pod(group);
        stream.pod(track);
        stream.pod(cursor);
        stream.pod(tick);
        stream.pod(tick_cost);
        stream.pod(active);
    }

    void start(unsigned effect_group, unsigned effect_track, std::uint64_t first_quantum,
               unsigned group_speed, unsigned track_speed, unsigned port_speed) {
        *this = {};
        group = effect_group;
        track = effect_track;
        active = true;
        time.start(first_quantum);
        auto speed = std::uint64_t(track_speed) * track_speed / 1000;
        speed = speed * group_speed / 1000;
        speed = speed * port_speed / 1000;
        tick_cost = effect_tick_cost(static_cast<unsigned>(speed));
    }

    std::uint64_t deadline(const SequenceBank &bank) const {
        const auto *selected = bank.effect(group, track);
        if (!selected || !tick_cost || cursor > selected->notes.size() || tick > selected->end_tick)
            throw std::runtime_error("Invalid restored EzMIDI effect position");
        const auto boundary = cursor < selected->notes.size() ? selected->notes[cursor].tick : selected->end_tick;
        if (boundary < tick) throw std::runtime_error("Nonmonotonic EzMIDI effect timeline");
        return time.next(tick_cost * (boundary - tick));
    }

    template <class Play>
    void advance(const SequenceBank &bank, unsigned port_gain, unsigned port_pan,
                 unsigned environment_gain, unsigned environment_pan,
                 std::uint64_t through, Play play) {
        if (!active) return;
        const auto *selected = bank.effect(group, track);
        if (!selected || !tick_cost || cursor > selected->notes.size() || tick > selected->end_tick)
            throw std::runtime_error("Invalid restored EzMIDI effect position");
        const auto &settings = bank.effects[group]->settings;
        const auto pan = std::clamp(int(port_pan + environment_pan + settings.pan
                                       + selected->settings.pan) - 256, -127, 127);
        while (cursor < selected->notes.size()) {
            const auto &note = selected->notes[cursor];
            if (note.tick < tick) throw std::runtime_error("Nonmonotonic EzMIDI effect timeline");
            if (through < time.quantum) return;
            tick += time.advance(tick_cost, note.tick - tick, through);
            if (tick != note.tick) return;
            ++cursor;
            const auto gain = unsigned(note.velocity) * port_gain * environment_gain / 16129u;
            const auto velocity = std::min(127u, gain * settings.gain * selected->settings.gain / 16129u);
            play(note, velocity, pan);
        }
        if (through < time.quantum) return;
        tick += time.advance(tick_cost, selected->end_tick - tick, through);
        active = tick != selected->end_tick;
    }
};

struct MidiPlayback {
    SequenceTime time;
    std::uint32_t cursor{}, tempo = 500000, repeats{}, elapsed_ticks{};
    bool active{};

    template <class Stream>
    void state(Stream &stream) {
        time.state(stream);
        stream.pod(cursor);
        stream.pod(tempo);
        stream.pod(repeats);
        stream.pod(elapsed_ticks);
        stream.pod(active);
    }

    void start(std::uint64_t first_quantum) {
        *this = {};
        active = true;
        time.start(first_quantum);
    }

    std::uint64_t deadline(const MidiTrack &track, unsigned speed) const {
        const auto &event = track.events.at(cursor);
        if (!tempo || elapsed_ticks > event.delta)
            throw std::runtime_error("Invalid restored EzMIDI MIDI delay");
        return time.next(midi_tick_cost(tempo, track.pulses_per_quarter, speed) * (event.delta - elapsed_ticks));
    }

    template <class Apply>
    void advance(const MidiTrack &track, unsigned speed, std::uint64_t through, Apply apply) {
        while (active) {
            if (cursor >= track.events.size() || !tempo)
                throw std::runtime_error("Invalid restored EzMIDI MIDI position");
            const auto &event = track.events[cursor];
            if (through < time.quantum) return;
            const auto cost = midi_tick_cost(tempo, track.pulses_per_quarter, speed);
            if (elapsed_ticks > event.delta)
                throw std::runtime_error("Invalid restored EzMIDI MIDI delay");
            elapsed_ticks += time.advance(cost, event.delta - elapsed_ticks, through);
            if (elapsed_ticks != event.delta) return;
            elapsed_ticks = 0;
            ++cursor;
            if (const auto *change = std::get_if<MidiTempo>(&event.command)) {
                tempo = change->microseconds_per_quarter;
            } else if (const auto *repeat = std::get_if<MidiRepeat>(&event.command)) {
                if (!repeat->count || repeats < repeat->count) {
                    if (repeat->count) ++repeats;
                    cursor = static_cast<std::uint32_t>(repeat->next_event);
                } else {
                    repeats = 0;
                }
            } else if (std::holds_alternative<MidiEnd>(event.command)) {
                active = false;
                apply(event);
            } else {
                apply(event);
            }
        }
    }
};

}
