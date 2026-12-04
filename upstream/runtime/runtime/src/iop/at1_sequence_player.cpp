#include "at1_sequence_player.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>

namespace ps2::iop::at1_ezmidi {

namespace {

unsigned level(unsigned value) { return std::min(value, 127u); }

unsigned midi_gain(const Port &port, const Channel &channel) {
    return ratio_q7(level((unsigned(channel.gain) * channel.game_gain * port.midi_gain) >> 14));
}

}

void Player::instrument(unsigned channel, unsigned bank) {
    auto &source = port(channel);
    if (source.instrument == bank) return;
    if (bank != no_bank) (void)banks_.get(bank);
    stop_port(channel, true);
    source.instrument = bank;
}

void Player::bind_midi(unsigned channel, unsigned bank) {
    auto &source = port(channel);
    if (source.midi_sequence == bank) return;
    if (bank != no_bank && !banks_.get(bank).sequences.midi)
        throw std::runtime_error("No MIDI track in selected EzMIDI sequence bank");
    if (source.midi.active) stop_midi(channel, true);
    source.midi_sequence = bank;
}

void Player::bind_effect(unsigned channel, unsigned bank) {
    auto &source = port(channel);
    if (source.effect_sequence == bank) return;
    if (bank != no_bank && banks_.get(bank).sequences.effects.empty())
        throw std::runtime_error("No effect track in selected EzMIDI sequence bank");
    stop_effect(channel, true);
    source.effect_sequence = bank;
}

bool Player::play_midi(unsigned channel, std::uint64_t now) {
    auto &source = port(channel);
    if (source.midi_sequence == no_bank || source.instrument == no_bank) return false;
    stop_midi_at(channel, now);
    for (auto &control : source.channels) {
        const auto game_gain = control.game_gain;
        control = {};
        control.game_gain = game_gain;
    }
    source.midi.start(next_quantum(now));
    midi_playing_ |= 1u << channel;
    schedule_changed_ = true;
    return true;
}

int Player::play_effect(unsigned channel, unsigned group, unsigned track, std::uint64_t now) {
    auto &source = port(channel);
    if (source.effect_sequence == no_bank || source.instrument == no_bank ||
        source.loaded_effects == 0xffffffffu)
        return -1;
    const auto &sequence = banks_.get(source.effect_sequence).sequences;
    const auto *selected = sequence.effect(group, track);
    if (!selected) return -1;
    const auto offset = std::countr_zero(std::rotr(~source.loaded_effects, int(next_handle_)));
    const auto handle = (next_handle_ + offset) % effect_slots;
    next_handle_ = (handle + 1) % effect_slots;
    source.effects[handle].start(group, track, next_quantum(now),
                                 sequence.effects[group]->settings.speed,
                                 selected->settings.speed, source.effect_speed);
    source.loaded_effects |= 1u << handle;
    source.running_effects |= 1u << handle;
    effect_playing_ |= 1u << channel;
    schedule_changed_ = true;
    return int(handle);
}

bool Player::effect_running(unsigned channel, unsigned handle) {
    return handle < effect_slots && (port(channel).running_effects & (1u << handle));
}

bool Player::midi_note(unsigned port_id, unsigned channel, unsigned program, unsigned key,
                       unsigned velocity, VoiceSource kind, unsigned pan, unsigned handle) {
    auto &port = this->port(port_id);
    if (port.instrument == no_bank || key >= 128 || channel >= port.channels.size()) return false;
    const auto &bank = banks_.get(port.instrument).instruments;
    const auto *selected = bank.program(program);
    if (!selected) return false;
    bool started = false;
    for (const auto &split : selected->splits) {
        if (key < split.low_note || key > split.high_note) continue;
        const auto &sample = split.sample;
        const auto &control = port.channels[channel];
        NoteVoice note;
        note.bank = port.instrument;
        note.wave = sample.wave;
        note.port = port_id;
        note.channel = channel;
        note.program = program;
        note.note = key;
        note.handle = handle;
        note.source = kind;
        note.group = port_id;
        note.priority = unsigned(port.priority) + sample.priority;
        note.semitones = int(key) + selected->transpose + split.transpose - sample.base_note;
        note.detune = selected->detune + split.detune + sample.detune;
        note.bend_down = split.bend_down;
        note.bend_up = split.bend_up;
        note.authored_pan = std::clamp(std::abs(int(selected->pan)) + std::abs(int(split.pan)) +
                                      std::abs(int(sample.pan)) - 128, 0, 127);
        note.pan = position_voice(note.authored_pan, int(pan) - 64, false);
        const auto gain_factor = unsigned(selected->gain) * split.gain * sample.gain;
        note.raw_gain = (gain_factor * std::max(1u, velocity)) >> 14;
        const auto channel_gain = kind == VoiceSource::midi ? midi_gain(port, control) : ratio_q7(control.gain);
        const auto expression = ratio_q7(control.expression);
        note.direct_gain_q16 = ((note.raw_gain * channel_gain * expression) >> 14) << 16;
        note.direct_pan_q12 = (note.pan.offset + 64) * 4096;
        const auto output_gain = voice_gain(note.raw_gain, channel_gain, expression,
                                            port.group_gain, note.pan);
        const auto bend = int(control.bend) - 8192;
        const auto range = bend < 0 ? note.bend_down : note.bend_up;
        const auto step = wave_pitch(bank.wave(note.wave).rate, note.semitones,
                                     note.detune + (int(range) * bend) / 8192);
        const VoiceParameters parameters{step, sample.attack_decay,
            sample.sustain_release, output_gain[0], output_gain[1], sample.routing};
        started = voices_.start(banks_, note, parameters, port.voice_limit) || started;
    }
    return started;
}

void Player::effect_note(unsigned port_id, unsigned handle, const EffectNote &note, unsigned gain,
                         int adjustment) {
    auto &port = this->port(port_id);
    const auto &bank = banks_.get(port.instrument).instruments;
    const auto *sample = bank.effect(note.bank, note.timbre);
    if (!sample) return;
    NoteVoice voice;
    voice.port = port_id;
    voice.handle = handle;
    voice.group = port_id;
    voice.source = VoiceSource::effect;
    voice.bank = port.instrument;
    voice.wave = sample->wave;
    voice.priority = unsigned(port.priority) + sample->priority;
    voice.semitones = sample->transpose;
    voice.detune = sample->detune;
    voice.authored_pan = sample->pan;
    voice.pan = position_voice(static_cast<std::int8_t>(sample->pan), adjustment, sample->phase_pan);
    voice.raw_gain = unsigned(sample->gain) * std::max(1u, gain);
    const auto gains = output_gain(voice.raw_gain, port.group_gain, voice.pan);
    const auto pitch = wave_pitch(bank.wave(voice.wave).rate, voice.semitones, voice.detune);
    const VoiceParameters parameters{pitch, sample->attack_decay, sample->sustain_release,
                                     gains[0], gains[1], sample->routing};
    voices_.start(banks_, voice, parameters, port.voice_limit);
}

void Player::play_note(unsigned port, unsigned handle, unsigned program, unsigned note,
                       unsigned gain, unsigned pan, std::uint64_t now) {
    if (program >= 128 || note >= 128) return;
    actions_.push_back({next_quantum(now), port, handle, program, note, level(gain), level(pan),
                        Action::start_note});
    schedule_changed_ = true;
}

void Player::move_note(unsigned port_id, unsigned handle, unsigned program, unsigned note,
                       unsigned gain, unsigned pan, unsigned duration, unsigned pan_controller,
                       std::uint64_t now) {
    if(program >= 128 || note >= 128) return;
    // A direct note starts on a synth boundary. Its modulation belongs in
    // the same ordered stream, including commands issued before key-on.
    actions_.push_back({next_quantum(now),port_id,handle,program,note,level(gain),level(pan),
                        Action::move_note,duration,pan_controller});
    schedule_changed_=true;
}

void Player::begin_note_ramp(const TimedAction &action) {
    const auto port_id=action.port,handle=action.handle,program=action.program_or_channel,note=action.note;
    const auto gain=action.gain,pan=action.pan,pan_controller=action.pan_controller;
    const auto &source=port(port_id);
    const auto at=action.due;
    const auto ticks = modulation_ticks(action.duration);
    const auto gain_ticks = std::max(2u, ticks) - 1;
    const auto pan_ticks = std::max(1u, ticks);
    voices_.change([=](const NoteVoice &voice) {
        return voice.source == VoiceSource::immediate && voice.port == port_id &&
               voice.handle == handle && voice.program == program && voice.note == note;
    }, [&](NoteVoice &voice) {
        const auto &control = source.channels[voice.channel];
        const auto base = level(gain) * level(gain);
        const auto target_gain = int((base * ratio_q7(control.gain) * ratio_q7(control.expression)) >> 14);
        const auto current_gain = (voice.direct_gain_q16 >> 16) * 65536;
        const auto gain_delta = target_gain * 65536 - current_gain;
        voice.direct_gain_ramp.start(at - 1, current_gain, target_gain,
                                     gain_delta, gain_ticks);

        last_ramp_quantum_ = std::max(last_ramp_quantum_, at - 1 + gain_ticks);
        schedule_changed_ = true;
        if (pan_controller != 12 && pan_controller != 13) return;

        const auto target_pan = int(level(pan));
        auto pan_delta = target_pan - voice.direct_pan_q12 / 4096;
        if (pan_controller == 12 && pan_delta <= 0) pan_delta += 256;
        if (pan_controller == 13 && pan_delta >= 0) pan_delta -= 256;
        voice.direct_pan_ramp.start(at, voice.direct_pan_q12, target_pan, pan_delta * 4096, pan_ticks);
        last_ramp_quantum_ = std::max(last_ramp_quantum_, at + pan_ticks);
    });
}

void Player::stop_note(unsigned port, unsigned handle, unsigned program, unsigned note, std::uint64_t now) {
    if (program >= 128 || note >= 128) return;
    actions_.push_back({next_quantum(now), port, handle, program, note, 0, 0, Action::stop_note});
    schedule_changed_ = true;
}

void Player::stop_midi_at(unsigned port_id, std::uint64_t now) {
    if (!port(port_id).midi.active) return;
    cancel_midi(port_id);
    actions_.push_back({next_quantum(now), port_id, 0, 0, 0, 0, 0, Action::stop_midi});
}

void Player::release_port_notes_at(unsigned port_id, std::uint64_t now) {
    // The port command changes ADSR2 immediately. The next synth quantum
    // delivers the pending key-off to the prepared voices.
    voices_.prepare_port_release(port_id);
    actions_.push_back({next_quantum(now), port_id, 0, 0, 0, 0, 0, Action::release_port});
    schedule_changed_ = true;
}

void Player::stop_port(unsigned port_id, bool immediate) {
    std::erase_if(actions_, [=](const auto &action) {
        return action.port == port_id && action.action <= Action::stop_midi;
    });
    stop_midi(port_id, immediate);
    stop_effect(port_id, immediate);
    voices_.stop([=](const NoteVoice &voice) { return voice.port == port_id; }, immediate);
}

void Player::release_port_notes(unsigned port_id) {
    if (std::erase_if(actions_, [=](const auto &action) {
            return action.port == port_id && action.action < Action::group_gain;
        }))
        schedule_changed_ = true;
    release_voices(port_id);
}

void Player::release_voices(unsigned port_id) {
    voices_.prepare_port_release(port_id);
    voices_.release_prepared_port(port_id);
}

void Player::stop_midi(unsigned port_id, bool immediate) {
    cancel_midi(port_id);
    release_midi_voices(port_id, immediate);
}

void Player::cancel_midi(unsigned port_id) {
    port(port_id).midi.active = false;
    midi_playing_ &= ~(1u << port_id);
    schedule_changed_ = true;
}

void Player::release_midi_voices(unsigned port_id, bool immediate) {
    voices_.stop([=](const NoteVoice &voice) {
        return voice.port == port_id && voice.source == VoiceSource::midi;
    }, immediate);
}

void Player::stop_effect(unsigned port_id, bool immediate) {
    auto &source = port(port_id);
    source.loaded_effects = source.running_effects = 0;
    effect_playing_ &= ~(1u << port_id);
    schedule_changed_ = true;
    voices_.stop([=](const NoteVoice &voice) {
        return voice.port == port_id && voice.source == VoiceSource::effect;
    }, immediate);
}

void Player::stop_effect(unsigned port_id, unsigned handle, bool immediate) {
    if (handle >= effect_slots) return;
    auto &source = port(port_id);
    const bool running = (source.running_effects & (1u << handle)) != 0;
    source.loaded_effects &= ~(1u << handle);
    source.running_effects &= ~(1u << handle);
    if (!source.running_effects) effect_playing_ &= ~(1u << port_id);
    schedule_changed_ = true;
    if (running) {
        voices_.stop([=](const NoteVoice &voice) {
            return voice.port == port_id && voice.source == VoiceSource::effect && voice.handle == handle;
        }, immediate);
    }
}

void Player::set_group_gain(unsigned port_id, unsigned gain) {
    auto &source = port(port_id);
    const auto level = std::min(gain, 256u);
    if (source.group_gain == level) return;
    source.group_gain = level;
    voices_.change([=](const NoteVoice &voice) { return voice.port == port_id; },
                   [&](NoteVoice &voice) { refresh_voice(source, voice); });
}

void Player::set_group_gain_at(unsigned port_id, unsigned gain, std::uint64_t now) {
    actions_.push_back({next_quantum(now), port_id, 0, 0, 0, std::min(gain, 256u), 0, Action::group_gain});
    schedule_changed_ = true;
}

void Player::set_midi_channel_gain_at(unsigned port_id, unsigned channel, unsigned gain, std::uint64_t now) {
    if (channel >= port(port_id).channels.size()) return;
    actions_.push_back({next_quantum(now), port_id, 0, channel, 0, gain, 0, Action::channel_gain});
    schedule_changed_ = true;
}

void Player::set_midi_channel_gain(unsigned port_id, unsigned channel, unsigned gain) {
    auto &source = port(port_id);
    if (source.channels[channel].game_gain == gain) return;
    source.channels[channel].game_gain = gain;
    refresh_channel(port_id, channel);
}

void Player::refresh_voice(const Port &source, NoteVoice &voice) {
    const auto &channel = source.channels[voice.channel];
    const auto bend = int(channel.bend) - 8192;
    const auto range = bend < 0 ? voice.bend_down : voice.bend_up;
    const auto adjust = (int(range) * bend) / 8192;
    if (voice.source == VoiceSource::midi)
        voice.pan = position_voice(voice.authored_pan, int(channel.pan) - 64, false);
    const auto base = voice.source == VoiceSource::immediate ? unsigned(voice.direct_gain_q16 >> 16) : voice.raw_gain;
    const auto gain = voice.source == VoiceSource::midi ? midi_gain(source, channel) : 128u;
    const auto expression = voice.source == VoiceSource::midi ? ratio_q7(channel.expression) : 128u;
    const auto gains = voice.absolute_pan
        ? modulated_gain(base, source.group_gain, voice.direct_pan_q12)
        : voice_gain(base, gain, expression, source.group_gain, voice.pan);
    const auto rate = banks_.get(voice.bank).instruments.wave(voice.wave).rate;
    const auto p = wave_pitch(rate, voice.semitones, voice.detune + adjust);
    voice.sound.update(p, gains[0], gains[1]);
}

void Player::advance_note_ramps(std::uint64_t through) {
    voices_.change([=](const NoteVoice &voice) {
        return voice.source == VoiceSource::immediate &&
               (voice.direct_gain_ramp.active(through) || voice.direct_pan_ramp.active(through));
    }, [&](NoteVoice &voice) {
        auto &gain = voice.direct_gain_ramp;
        if (gain.active(through)) voice.direct_gain_q16 = std::int32_t(gain.value(through, 16));
        auto &pan = voice.direct_pan_ramp;
        if (pan.active(through)) {
            auto position = std::int32_t(pan.value(through, 12));
            if (position > 127 * 4096) position -= 255 * 4096;
            if (position < -128 * 4096 + 1) position += 255 * 4096;
            voice.direct_pan_q12 = position;
            voice.absolute_pan = true;
        }
        refresh_voice(ports_[voice.port], voice);
    });
}

void Player::refresh_channel(unsigned port_id, unsigned channel) {
    const auto &source = port(port_id);
    voices_.change([=](const NoteVoice &voice) {
        return voice.port == port_id && voice.channel == channel && voice.source == VoiceSource::midi;
    }, [&](NoteVoice &voice) { refresh_voice(source, voice); });
}

void Player::note_off(unsigned port_id, unsigned channel, unsigned note) {
    const bool hold = port(port_id).channels[channel].sustain;
    voices_.change([=](const NoteVoice &voice) {
        return voice.source == VoiceSource::midi && voice.port == port_id && voice.channel == channel &&
               voice.note == note;
    }, [&](NoteVoice &voice) {
        voices_.hold_or_release(voice, hold);
    });
}

void Player::midi_event(unsigned port_id, const MidiEvent &event) {
    auto &source = port(port_id);
    auto &channel = source.channels.at(event.channel);
    if (const auto *key = std::get_if<MidiKeyOn>(&event.command)) {
        midi_note(port_id, event.channel, channel.program, key->note, key->velocity,
                  VoiceSource::midi, channel.pan, 0);
    } else if (const auto *key = std::get_if<MidiKeyOff>(&event.command)) {
        note_off(port_id, event.channel, key->note);
    } else if (const auto *program = std::get_if<MidiSelectProgram>(&event.command)) {
        channel.program = program->program;
    } else if (const auto *pitch = std::get_if<MidiPitch>(&event.command)) {
        channel.bend = pitch->bend;
        refresh_channel(port_id, event.channel);
    } else if (const auto *control = std::get_if<MidiControl>(&event.command)) {
        switch (control->controller) {
        case Controller::volume: channel.gain = control->value; break;
        case Controller::pan: channel.pan = control->value; break;
        case Controller::expression: channel.expression = control->value; break;
        case Controller::modulation:
        case Controller::portamento_time:
        case Controller::portamento_control:
        case Controller::portamento:
            // Installed MIDI banks leave modulation and portamento disabled.
            break;
        case Controller::parameter_low: channel.parameter_low = control->value; break;
        case Controller::parameter_high: channel.parameter_high = control->value; break;
        case Controller::sustain:
            channel.sustain = control->value >= 64;
            if (!channel.sustain) {
                voices_.release_pedal([=](const NoteVoice &voice) {
                    return voice.source == VoiceSource::midi && voice.port == port_id &&
                           voice.channel == event.channel && voice.held;
                });
            }
            break;
        case Controller::data_entry: {
            const auto core = (channel.parameter_low >> 4) & 1u;
            if (channel.parameter_high == 2 && control->value == 4 &&
                (channel.parameter_low & 15u) == 0) {
                spu2::set_sequence_studio_reverb(core);
            } else if (channel.parameter_high == 3 && (channel.parameter_low & 15u) == 0) {
                spu2::set_sequence_reverb_depth(core, std::uint16_t(control->value) << 8);
            }
            // The authored delay and feedback controls have no effect in mode 4.
            break;
        }
        case Controller::data_entry_low:
            break;
        }
        refresh_channel(port_id, event.channel);
    } else if (std::holds_alternative<MidiEnd>(event.command)) {
        stop_midi(port_id, false);
    }
}

void Player::apply(const TimedAction &action) {
    switch (action.action) {
    case Action::start_note:
        midi_note(action.port, 0, action.program_or_channel, action.note, action.gain,
                  VoiceSource::immediate, action.pan, action.handle);
        break;
    case Action::move_note:
        begin_note_ramp(action);
        break;
    case Action::stop_note:
        voices_.stop([&](const NoteVoice &voice) {
            return voice.source == VoiceSource::immediate && voice.port == action.port &&
                   voice.handle == action.handle && voice.program == action.program_or_channel &&
                   voice.note == action.note;
        }, false);
        break;
    case Action::stop_midi:
        release_midi_voices(action.port, false);
        break;
    case Action::release_port:
        voices_.release_prepared_port(action.port);
        break;
    case Action::group_gain:
        set_group_gain(action.port, action.gain);
        break;
    case Action::channel_gain:
        set_midi_channel_gain(action.port, action.program_or_channel, action.gain);
        break;
    }
}

void Player::advance(std::uint64_t through) {
    if (through <= last_quantum_) return;
    const auto previous_quantum=last_quantum_;
    last_quantum_ = through;
    const auto actions_done = std::find_if(actions_.begin(), actions_.end(),
                                           [=](const auto &action) { return action.due > through; });
    for (auto it = actions_.begin(); it != actions_done; ++it) {
        if (it->action >= Action::stop_midi) apply(*it);
    }
    for (auto playing = midi_playing_; playing; playing &= playing - 1) {
        const auto id = std::countr_zero(playing);
        auto &source = ports_[id];
        const auto &track = banks_.get(source.midi_sequence).sequences.midi.value();
        source.midi.advance(track, source.midi_speed, through,
                            [&](const MidiEvent &event) { midi_event(id, event); });
    }
    for (auto playing = effect_playing_; playing; playing &= playing - 1) {
        const auto id = std::countr_zero(playing);
        auto &source = ports_[id];
        const auto &sequence = banks_.get(source.effect_sequence).sequences;
        for (auto effects = source.running_effects; effects; effects &= effects - 1) {
            const auto handle = std::countr_zero(effects);
            auto &effect = source.effects[handle];
            effect.advance(sequence, source.effect_gain, source.effect_pan, 127, 64,
                           through,
                           [&](const EffectNote &event, unsigned gain, int pan) {
                               effect_note(id, handle, event, gain, pan);
                           });
            if (!effect.active) source.running_effects &= ~(1u << handle);
        }
        if (!source.running_effects) effect_playing_ &= ~(1u << id);
    }
    for (auto it = actions_.begin(); it != actions_done; ++it) {
        if (it->action < Action::stop_midi) apply(*it);
    }
    // Gain ramps advance only after the ordered start/move/stop events
    // have established their owners. A move at key-on therefore contributes
    // its first gain step to the very first rendered quantum.
    if(previous_quantum<last_ramp_quantum_)advance_note_ramps(through);
    actions_.erase(actions_.begin(), actions_done);
    schedule_changed_ = true;
}

std::uint64_t Player::next_deadline() {
    if (!schedule_changed_) return deadline_;
    auto next = last_quantum_ < last_ramp_quantum_ ? last_quantum_ + 1 : no_deadline;
    if (!actions_.empty()) next = std::min(next, actions_.front().due);
    for (auto playing = midi_playing_; playing; playing &= playing - 1) {
        const auto &port = ports_[std::countr_zero(playing)];
        const auto &track = banks_.get(port.midi_sequence).sequences.midi.value();
        next = std::min(next, port.midi.deadline(track, port.midi_speed));
    }
    for (auto playing = effect_playing_; playing; playing &= playing - 1) {
        const auto &port = ports_[std::countr_zero(playing)];
        const auto &bank = banks_.get(port.effect_sequence).sequences;
        for (auto running = port.running_effects; running; running &= running - 1) {
            const auto &effect = port.effects[std::countr_zero(running)];
            next = std::min(next, effect.deadline(bank));
        }
    }
    if (next <= last_quantum_) throw std::runtime_error("Nonadvancing EzMIDI deadline");
    deadline_ = next;
    schedule_changed_ = false;
    return next;
}

void Player::render(std::uint64_t cycles, spu2::SequenceBus output, std::size_t frames) {
    while (frames) {
        const auto deadline = next_deadline();
        if (deadline == no_deadline) {
            voices_.render(banks_, output, frames);
            return;
        }
        const auto at = quantum(cycles);
        if (at >= deadline) {
            advance(at);
            continue;
        }
        const auto remaining = origin_ + deadline * cycles_per_quantum - cycles;
        const auto batch = std::min<std::uint64_t>(frames, (remaining + audio_sample_cycles - 1) /
                                                           audio_sample_cycles);
        voices_.render(banks_, output, batch);
        frames -= batch;
        cycles += batch * audio_sample_cycles;
        for (unsigned core = 0; core < 2; ++core) {
            output.dry[core] += batch;
            output.wet[core] += batch;
        }
    }
}

}
