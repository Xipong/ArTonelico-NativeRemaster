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
    bool held{}, detached{}, absolute_pan{};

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
        stream.pod(detached);
        stream.pod(absolute_pan);
    }
};

class ActiveVoices {
public:
    static constexpr std::array<unsigned, 2> capacity{24, 22};
    static constexpr unsigned maximum = capacity[0] + capacity[1];

    void clear() { entries_.clear(); serial_ = 0; }

    bool start(Banks &banks, NoteVoice note, VoiceParameters parameters, unsigned group_limit) {
        const auto free_on = [&](unsigned core) {
            return capacity[core] - std::ranges::count(entries_, core, &NoteVoice::core);
        };
        const unsigned route = parameters.routing & 0x30u;
        const bool fixed_core = route == 0x10u || route == 0x20u;
        unsigned core = fixed_core ? unsigned(route == 0x20u) : unsigned(free_on(1) > free_on(0));
        const auto in_group = [&](const NoteVoice &old) {
            return old.group == note.group && !old.detached;
        };
        if (group_limit && std::ranges::count_if(entries_, in_group) >= group_limit) {
            auto victim = candidate(in_group, note.priority, true);
            if (victim == entries_.end()) return false;
            victim->sound.release_quickly();
            victim->detached = true;
        }
        if (!free_on(core)) {
            auto victim = candidate([&](const NoteVoice &old) { return !fixed_core || old.core == core; },
                                    note.priority, false);
            if (victim == entries_.end()) return false;
            core = victim->core;
            entries_.erase(victim);
        }
        note.core = static_cast<std::uint8_t>(core);
        note.serial = ++serial_;
        note.sound.start(banks.get(note.bank).instruments.blocks(note.wave), parameters);
        if (!note.sound.active()) return false;
        entries_.push_back(std::move(note));
        return true;
    }

    void render(Banks &banks, spu2::SequenceBus output, std::size_t frames) {
        for (auto &voice : entries_)
            voice.sound.mix(banks.get(voice.bank).instruments.blocks(voice.wave),
                            output.dry[voice.core], output.wet[voice.core], frames);
        std::erase_if(entries_, [](const NoteVoice &voice) { return !voice.sound.active(); });
    }

    template<class Select, class Update>
    void change(Select matches, Update update) {
        for (auto &voice : entries_)
            if (matches(voice)) update(voice);
    }

    template<class Select>
    void stop(Select matches, bool immediately) {
        if (immediately) {
            std::erase_if(entries_, matches);
        } else {
            change(matches, [](NoteVoice &voice) { voice.sound.release(); });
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
                !voice.sound.matches(banks.get(voice.bank).instruments.blocks(voice.wave)))
                throw std::runtime_error("Invalid restored EzMIDI voice");
        }
    }

private:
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
