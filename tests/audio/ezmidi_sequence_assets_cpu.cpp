#include "at1_ezmidi_sequence.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <vector>

namespace sequence = ps2::iop::at1_ezmidi;

int main(int argc, char **argv) {
    assert(argc == 2);
    std::size_t banks{}, effect_tracks{}, effect_notes{}, midi_tracks{}, midi_events{};
    for (const auto &file : std::filesystem::directory_iterator(argv[1])) {
        std::ifstream stream(file.path(), std::ios::binary);
        assert(stream.is_open());
        const std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>{stream}, {});
        const auto bank = sequence::decode_sequence_bank(bytes);
        ++banks;
        for (const auto &group : bank.effects) {
            if (!group) continue;
            for (const auto &track : group->tracks) {
                if (!track) continue;
                ++effect_tracks;
                effect_notes += track->notes.size();
            }
        }
        if (bank.midi) {
            ++midi_tracks;
            midi_events += bank.midi->events.size();
            std::size_t repeats{};
            for (const auto &event : bank.midi->events) {
                if (const auto *loop = std::get_if<sequence::MidiRepeat>(&event.command)) {
                    ++repeats;
                    assert(loop->id == 1 && loop->count == 0);
                }
            }
            assert(repeats == 1);
        }

        const auto name = file.path().filename().string();
        if (name == "se_SYSTEM.fp") {
            assert(!bank.midi);
            assert(bank.effects.size() == 1 && bank.effects[0]->settings.speed == 1000);
            const auto *const effect = bank.effect(0, 0);
            assert(effect && effect->end_tick == 0 && effect->notes.size() == 2);
            assert(effect->notes[0].timbre == 0 && effect->notes[1].timbre == 1);
            assert(effect->notes[0].velocity == 127 && effect->notes[1].tick == 0);
            assert(!bank.effect(0, 13));
        }
        if (name == "se_ANM_BASIC.fp") {
            const auto *const series = bank.effect(0, 1);
            assert(series && series->notes.size() == 13 && series->end_tick == 960);
            for (unsigned step = 0; step < 13; ++step) {
                const auto &note = series->notes[step];
                assert(note.tick == step * 80 && note.timbre == step + 1);
            }
        }
        if (name == "seenv_ENV_TOWN01.fp") {
            assert(bank.midi && bank.effects.empty());
            const auto &midi = *bank.midi;
            assert(midi.pulses_per_quarter == 960 && midi.events.size() == 15);
            assert(std::get<sequence::MidiTempo>(midi.events[8].command).microseconds_per_quarter == 1500000);
            assert(midi.events[9].delta == 0 && std::get<sequence::MidiKeyOn>(midi.events[9].command).note == 60);
            assert(midi.events[10].delta == 11520);
            const auto &loop = std::get<sequence::MidiRepeat>(midi.events[13].command);
            assert(loop.next_event == 8);

            auto stationary_loop = bytes;
            // Set the four positive deltas inside this authored repeat to zero
            // while retaining every opcode and the length of the encoded delta.
            stationary_loop[0x69] = stationary_loop[0x7b] = stationary_loop[0x7e] = 0;
            stationary_loop[0x74] = 0x80;
            bool refused{};
            try {
                (void)sequence::decode_sequence_bank(stationary_loop);
            } catch (const std::runtime_error &error) {
                refused = std::string_view(error.what()) == "Invalid EzMIDI MIDI repeat";
            }
            assert(refused);
        }
        if (name == "seenv_ENV_HORN02.fp" || name == "seenv_ENV_WIND04.fp") {
            assert(bank.midi && bank.effect(0, 0));
        }
        if (name == "bgm_qv_chikaku.fp") {
            assert(bank.midi && bank.effects.empty());
            const auto &midi = *bank.midi;
            assert(midi.pulses_per_quarter == 480 && midi.events.size() == 4742);
            const auto &loop = std::get<sequence::MidiRepeat>(midi.events[4740].command);
            assert(loop.next_event == 127);
            unsigned end_tick{};
            for (const auto &event : midi.events) end_tick += event.delta;
            assert(end_tick == 86640);
        }
    }
    assert(banks == 39 && effect_tracks == 204 && effect_notes == 556);
    assert(midi_tracks == 34 && midi_events == 5237);
}
