#pragma once

#include "at1_sequence_pitch.hpp"
#include "at1_sequence_playback.hpp"
#include "at1_sequence_voices.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace ps2::iop::at1_ezmidi {

inline constexpr unsigned no_bank = static_cast<unsigned>(bank_assets.size());
inline constexpr unsigned port_count = 16;
inline constexpr unsigned effect_slots = 32;
inline constexpr std::uint64_t audio_sample_cycles = 768;

struct Channel {
    std::uint8_t program{};
    std::uint8_t gain = 127;
    std::uint8_t game_gain = 128;
    std::uint8_t expression = 127;
    std::uint8_t pan = 64;
    std::uint8_t parameter_high = 127;
    std::uint8_t parameter_low = 127;
    std::uint16_t bend = 8192;
    bool sustain{};

    template <class Stream>
    void state(Stream &stream) {
        stream.pod(program);
        stream.pod(gain);
        stream.pod(game_gain);
        stream.pod(expression);
        stream.pod(pan);
        stream.pod(parameter_high);
        stream.pod(parameter_low);
        stream.pod(bend);
        stream.pod(sustain);
        if (program >= 128 || gain >= 128 || expression >= 128 ||
            pan >= 128 || bend >= 16384)
            throw std::runtime_error("Invalid restored EzMIDI channel state");
    }
};

struct Port {
    std::uint32_t instrument = no_bank;
    std::uint32_t midi_sequence = no_bank;
    std::uint32_t effect_sequence = no_bank;
    std::uint16_t effect_speed = 1000;
    std::uint16_t midi_speed = 256;
    std::uint16_t group_gain = 256;
    std::uint8_t midi_gain = 128;
    std::uint8_t effect_gain = 127;
    std::uint8_t effect_pan = 64;
    std::uint8_t voice_limit = 48;
    std::uint8_t priority{};
    MidiPlayback midi;
    std::uint32_t loaded_effects{}, running_effects{};
    std::array<EffectPlayback, effect_slots> effects;
    std::array<Channel, 16> channels;

    template <class Stream>
    void state(Stream &stream) {
        stream.pod(instrument);
        stream.pod(midi_sequence);
        stream.pod(effect_sequence);
        stream.pod(effect_speed);
        stream.pod(midi_speed);
        stream.pod(group_gain);
        stream.pod(midi_gain);
        stream.pod(effect_gain);
        stream.pod(effect_pan);
        stream.pod(voice_limit);
        stream.pod(priority);
        midi.state(stream);
        stream.pod(loaded_effects);
        stream.pod(running_effects);
        if (running_effects & ~loaded_effects)
            throw std::runtime_error("Invalid restored EzMIDI effect slots");
        for (auto loaded = loaded_effects; loaded; loaded &= loaded - 1)
            effects[std::countr_zero(loaded)].state(stream);
        for (auto &channel : channels) channel.state(stream);
        if (instrument > no_bank || midi_sequence > no_bank || effect_sequence > no_bank ||
            (midi.active && midi_sequence == no_bank) || (loaded_effects && effect_sequence == no_bank))
            throw std::runtime_error("Invalid restored EzMIDI port asset");
    }
};

class Player {
public:
    void reset(std::uint64_t now) {
        ports_ = {};
        voices_.clear();
        actions_.clear();
        origin_ = now;
        last_quantum_ = last_ramp_quantum_ = 0;
        midi_playing_ = effect_playing_ = 0;
        next_handle_ = 0;
        schedule_changed_ = true;
    }

    Port &port(unsigned channel) {
        if (channel >= ports_.size()) throw std::runtime_error("Invalid EzMIDI port");
        return ports_[channel];
    }

    void instrument(unsigned channel, unsigned bank);
    void preload(unsigned bank) { (void)banks_.get(bank); }
    void bind_midi(unsigned channel, unsigned bank);
    void bind_effect(unsigned channel, unsigned bank);
    bool play_midi(unsigned channel, std::uint64_t now);
    int play_effect(unsigned channel, unsigned group, unsigned track, std::uint64_t now);
    bool effect_running(unsigned channel, unsigned handle);
    void play_note(unsigned port, unsigned handle, unsigned program, unsigned note,
                   unsigned gain, unsigned pan, std::uint64_t now);
    void move_note(unsigned port, unsigned handle, unsigned program, unsigned note,
                   unsigned gain, unsigned pan, unsigned duration, unsigned pan_controller,
                   std::uint64_t now);
    void stop_note(unsigned port, unsigned handle, unsigned program, unsigned note, std::uint64_t now);
    void stop_midi_at(unsigned port, std::uint64_t now);
    void release_port_notes_at(unsigned port, std::uint64_t now);
    void stop_midi(unsigned channel, bool immediate);
    void stop_effect(unsigned channel, bool immediate);
    void stop_effect(unsigned channel, unsigned handle, bool immediate);
    void stop_port(unsigned channel, bool immediate);
    void release_port_notes(unsigned channel);
    void set_group_gain(unsigned channel, unsigned gain);
    void set_group_gain_at(unsigned port, unsigned gain, std::uint64_t now);
    void set_midi_channel_gain_at(unsigned port, unsigned channel, unsigned gain, std::uint64_t now);
    void render(std::uint64_t cycles, spu2::SequenceBus output, std::size_t frames);

    template <class Stream>
    void state(Stream &stream) {
        stream.pod(origin_);
        stream.pod(last_quantum_);
        stream.pod(last_ramp_quantum_);
        stream.pod(next_handle_);
        if (next_handle_ >= effect_slots)
            throw std::runtime_error("Invalid restored EzMIDI effect handle");
        for (auto &port : ports_) port.state(stream);
        voices_.state(stream, banks_);
        const auto count = stream.count(actions_.size());
        if (count > 2 * port_count * effect_slots)
            throw std::runtime_error("Invalid restored EzMIDI action count");
        if (stream.loading()) actions_.resize(count);
        for (auto &action : actions_) action.state(stream);
        if (stream.loading()) {
            midi_playing_ = effect_playing_ = 0;
            schedule_changed_ = true;
            for (unsigned id = 0; id < ports_.size(); ++id) {
                if (ports_[id].midi.active) midi_playing_ |= 1u << id;
                if (ports_[id].running_effects) effect_playing_ |= 1u << id;
            }
        }
    }

private:
    static constexpr auto no_deadline = std::numeric_limits<std::uint64_t>::max();

    enum class Action : std::uint8_t { start_note, move_note, stop_note, stop_midi, release_port, group_gain, channel_gain };

    struct TimedAction {
        std::uint64_t due{};
        unsigned port{}, handle{}, program_or_channel{}, note{}, gain{}, pan{};
        Action action{};
        unsigned duration{}, pan_controller{};

        template <class Stream>
        void state(Stream &stream) {
            stream.pod(due);
            stream.pod(port);
            stream.pod(handle);
            stream.pod(program_or_channel);
            stream.pod(note);
            stream.pod(gain);
            stream.pod(pan);
            stream.pod(action);
            if(action==Action::move_note) {
                stream.pod(duration);
                stream.pod(pan_controller);
            }
            const auto maximum_gain = action == Action::group_gain ? 256u :
                                      action == Action::channel_gain ? 255u : 127u;
            const auto program_limit = action == Action::channel_gain ? 16u : 128u;
            if (action > Action::channel_gain || port >= port_count || handle >= 256 ||
                program_or_channel >= program_limit || note >= 128 || gain > maximum_gain || pan >= 128)
                throw std::runtime_error("Invalid restored EzMIDI action");
        }
    };

    std::uint64_t quantum(std::uint64_t now) const {
        return now < origin_ ? 0 : (now - origin_) / cycles_per_quantum;
    }
    std::uint64_t next_quantum(std::uint64_t now) const {
        return std::max(last_quantum_, quantum(now)) + 1;
    }
    void advance(std::uint64_t through);
    void apply(const TimedAction &action);
    void begin_note_ramp(const TimedAction &action);
    void cancel_midi(unsigned port);
    void release_midi_voices(unsigned port, bool immediate);
    void release_voices(unsigned port);
    void set_midi_channel_gain(unsigned port, unsigned channel, unsigned gain);
    std::uint64_t next_deadline();
    void midi_event(unsigned port, const MidiEvent &event);
    void effect_note(unsigned port, unsigned handle, const EffectNote &note, unsigned gain, int pan);
    void note_off(unsigned port, unsigned channel, unsigned note);
    bool midi_note(unsigned port, unsigned channel, unsigned program, unsigned key,
                   unsigned velocity, VoiceSource kind, unsigned pan, unsigned handle);
    void refresh_channel(unsigned port, unsigned channel);
    void refresh_voice(const Port &, NoteVoice &);
    void advance_note_ramps(std::uint64_t through);

    Banks banks_;
    ActiveVoices voices_;
    std::vector<TimedAction> actions_;
    std::array<Port, port_count> ports_;
    std::uint64_t origin_{}, last_quantum_{}, last_ramp_quantum_{};
    std::uint32_t midi_playing_{}, effect_playing_{};
    unsigned next_handle_{};
    std::uint64_t deadline_ = no_deadline;
    bool schedule_changed_ = true;
};

}
