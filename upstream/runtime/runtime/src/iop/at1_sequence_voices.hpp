#pragma once

#include "at1_sequence_assets.hpp"
#include "at1_sequence_gain.hpp"
#include "at1_sequence_ramp.hpp"
#include "at1_sequence_voice.hpp"
#include "spu2.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

namespace ps2::iop::at1_ezmidi {

enum class VoiceSource : std::uint8_t { midi, effect, immediate };

struct NoteVoice {
    static constexpr std::uint8_t group_member = 0;
    static constexpr std::uint8_t detached_from_group = 1;
    static constexpr std::uint8_t first_free_slot = 2;

    Voice sound;
    std::uint32_t bank{}, wave{};
    std::uint32_t serial{};
    std::uint32_t raw_gain{};
    std::int32_t direct_gain_q16{};
    std::int32_t direct_pan_q12{};
    NoteRamp direct_gain_ramp, direct_pan_ramp;
    std::uint16_t bend_down{}, bend_up{}, priority{};
    std::int16_t semitones{}, detune{}, authored_pan{};
    Pan pan;
    VoiceSource source{};
    std::uint8_t port{}, channel{}, program{}, note{}, handle{}, group{}, core{};
    bool held{};
    std::uint8_t slot_state = group_member;
    bool absolute_pan{};

    bool returned_slot() const { return slot_state >= first_free_slot; }

    template <class Stream>
    void state(Stream &stream) {
        sound.state(stream);
        stream.pod(bank);
        stream.pod(wave);
        stream.pod(serial);
        stream.pod(raw_gain);
        stream.pod(direct_gain_q16);
        stream.pod(direct_pan_q12);
        direct_gain_ramp.state(stream);
        direct_pan_ramp.state(stream);
        stream.pod(bend_down);
        stream.pod(bend_up);
        stream.pod(priority);
        stream.pod(semitones);
        stream.pod(detune);
        stream.pod(authored_pan);
        stream.pod(pan.offset);
        stream.pod(pan.negative_phase);
        stream.pod(source);
        stream.pod(port);
        stream.pod(channel);
        stream.pod(program);
        stream.pod(note);
        stream.pod(handle);
        stream.pod(group);
        stream.pod(core);
        stream.pod(held);
        stream.pod(slot_state);
        stream.pod(absolute_pan);
    }
};

class ActiveVoices {
public:
    static constexpr std::array<unsigned, 2> capacity{24, 22};
    static constexpr unsigned maximum = capacity[0] + capacity[1];

    void clear() { entries_.clear(); serial_ = 0; }

    bool start(Banks &banks, NoteVoice note, VoiceParameters parameters, unsigned group_limit) {
        note.sound.start(banks.get(note.bank).instruments.blocks(note.wave), parameters);
        if (!note.sound.active()) return false;
        const unsigned route = parameters.routing & 0x30u;
        const bool fixed_core = route == 0x10u || route == 0x20u;
        unsigned core = fixed_core ? unsigned(route == 0x20u) : unsigned(free_on(1) > free_on(0));
        const auto in_group = [&](const NoteVoice &old) {
            return old.group == note.group && old.slot_state == NoteVoice::group_member;
        };
        if (group_limit && std::ranges::count_if(entries_, in_group) >= group_limit) {
            auto victim = candidate(in_group, note.priority, true);
            if (victim == entries_.end()) return false;
            victim->sound.prepare_fast_release();
            release(*victim);
            victim->slot_state = NoteVoice::detached_from_group;
        }
        if (!free_on(core)) {
            auto victim = candidate([&](const NoteVoice &old) { return !fixed_core || old.core == core; },
                                    note.priority, false);
            if (victim == entries_.end()) return false;
            core = victim->core;
            entries_.erase(victim);
        } else {
            acquire_slot(core);
        }
        note.core = static_cast<std::uint8_t>(core);
        note.serial = ++serial_;
        entries_.push_back(std::move(note));
        return true;
    }

    void render(Banks &banks, spu2::SequenceBus output, std::size_t frames) {
        for (auto &voice : entries_)
            voice.sound.mix(banks.get(voice.bank).instruments.blocks(voice.wave),
                            output.dry[voice.core], output.wet[voice.core], frames);
        std::erase_if(entries_, [](const NoteVoice &voice) { return !voice.sound.active(); });
    }

    void prepare_port_release(unsigned port) {
        const auto order = [](const NoteVoice &voice) {
            const auto list = voice.sound.releasing() ? 0u : voice.held ? 2u : 1u;
            return std::tuple{voice.channel, list, voice.serial};
        };
        for_ordered([=](const NoteVoice &voice) { return voice.port == port; }, order, [&](NoteVoice &voice) {
            // A returned slot remains in the free FIFO while its old DSP voice
            // fades. Track its position only while a tail occupies that slot.
            voice.slot_state = NoteVoice::first_free_slot + free_on(voice.core);
            voice.sound.prepare_fast_release();
        });
    }

    void release_prepared_port(unsigned port) {
        for (auto &voice : entries_)
            if (voice.port == port && voice.returned_slot()) voice.sound.release();
    }

    void hold_or_release(NoteVoice &voice, bool hold) {
        if (voice.sound.releasing()) return;
        if (!hold) {
            release(voice);
        } else if (!voice.held) {
            voice.held = true;
            voice.serial = ++serial_;
        }
    }

    template<class Select>
    void release_pedal(Select matches) {
        for_ordered(matches, [](const NoteVoice &voice) { return -std::int64_t(voice.serial); },
                    [&](NoteVoice &voice) { release(voice); });
    }

    template<class Select, class Update>
    void change(Select matches, Update update) {
        for (auto &voice : entries_)
            if (!voice.returned_slot() && matches(voice)) update(voice);
    }

    template<class Select>
    void stop(Select matches, bool immediately) {
        if (immediately) {
            std::erase_if(entries_, [&](const NoteVoice &voice) {
                return !voice.returned_slot() && matches(voice);
            });
        } else {
            change(matches, [&](NoteVoice &voice) { release(voice); });
        }
    }

    template <class Stream>
    void state(Stream &stream, Banks &banks) {
        stream.pod(serial_);
        const auto count = stream.count(entries_.size());
        if (count > maximum) throw std::runtime_error("Invalid restored EzMIDI voice count");
        if (stream.loading()) entries_.resize(count);
        for (auto &voice : entries_) {
            voice.state(stream);
            if (voice.core > 1 || voice.bank >= bank_assets.size() ||
                voice.port >= 16 || voice.channel >= 16 || voice.note >= 128 ||
                voice.source > VoiceSource::immediate ||
                voice.slot_state >= NoteVoice::first_free_slot + capacity[voice.core] ||
                !voice.sound.matches(banks.get(voice.bank).instruments.blocks(voice.wave)))
                throw std::runtime_error("Invalid restored EzMIDI voice");
        }
        std::array<std::uint32_t, 2> returned{};
        const std::array free{free_on(0), free_on(1)};
        if (free[0] > capacity[0] || free[1] > capacity[1])
            throw std::runtime_error("Too many restored EzMIDI voices on one mixer bus");
        for (const auto &voice : entries_) {
            if (!voice.returned_slot()) continue;
            const auto position = unsigned(voice.slot_state - NoteVoice::first_free_slot);
            const auto bit = 1u << position;
            if (position >= free[voice.core] || (returned[voice.core] & bit))
                throw std::runtime_error("Invalid restored EzMIDI free slot");
            returned[voice.core] |= bit;
        }
    }

private:
    void release(NoteVoice &voice) {
        if (!voice.sound.releasing()) voice.serial = ++serial_;
        voice.held = false;
        voice.sound.release();
    }

    template<class Select, class Order, class Update>
    void for_ordered(Select matches, Order order, Update update) {
        std::array<NoteVoice *, maximum> selected;
        auto end = selected.begin();
        for (auto &voice : entries_)
            if (!voice.returned_slot() && matches(voice)) *end++ = &voice;
        std::sort(selected.begin(), end, [&](const auto *a, const auto *b) { return order(*a) < order(*b); });
        for (auto it = selected.begin(); it != end; ++it) update(**it);
    }

    unsigned free_on(unsigned core) const {
        const auto assigned = std::ranges::count_if(entries_, [=](const NoteVoice &voice) {
            return voice.core == core && !voice.returned_slot();
        });
        return capacity[core] - assigned;
    }

    void acquire_slot(unsigned core) {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->core == core && it->slot_state == NoteVoice::first_free_slot) {
                entries_.erase(it);
                break;
            }
        }
        for (auto &voice : entries_)
            if (voice.core == core && voice.slot_state > NoteVoice::first_free_slot) --voice.slot_state;
    }
    template <class Eligible>
    std::vector<NoteVoice>::iterator candidate(Eligible eligible, unsigned priority, bool same_group) {
        auto lowest = entries_.end();
        const auto rank = [&](const NoteVoice &voice) {
            return std::tuple{
                voice.sound.releasing() == same_group,
                voice.priority,
                same_group ? -std::int64_t(voice.serial) : voice.sound.envelope_level()};
        };
        for (auto entry = entries_.begin(); entry != entries_.end(); ++entry) {
            if (!eligible(*entry) || entry->priority > priority) continue;
            if (lowest == entries_.end() || rank(*entry) < rank(*lowest)) lowest = entry;
        }
        return lowest;
    }

    std::vector<NoteVoice> entries_;
    std::uint32_t serial_{};
};

}
