#include "iop/at1_sequence_player.hpp"
#include "iop/at1_spu_mixer.hpp"
#include "iop/spu2.cpp"
#include "ps2/disc.hpp"
#include "ps2/state.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using namespace ps2::iop;
namespace seq = ps2::iop::at1_ezmidi;
std::filesystem::path directory;
std::uint64_t clock_now{}, next_tick{};
kernel::JobHandler tick_handler;

std::vector<std::uint8_t> resource(std::string_view name) {
    std::ifstream file(directory / std::filesystem::path(name).filename(), std::ios::binary);
    if (!file) throw std::runtime_error("Missing extracted original audio resource");
    return {std::istreambuf_iterator<char>(file), {}};
}

void require(bool condition, const char *why) {
    if (!condition) throw std::runtime_error(why);
}

struct SynthWrite {
    unsigned address;
    std::uint16_t value;
};

// First authored NoteOn measured by running the exact retail IRXs through
// modsesq/modmidi -> modhsyn -> libsd, with only IOP services supplied by host.
// Values before each KON include both SSA pointers, both pitches and ADSRs.
constexpr std::array<SynthWrite, 16> system_start{{
    {0x170, 12700}, {0x172, 0}, {0x174, 3763}, {0x176, 33023}, {0x178, 24527},
    {0x2d4, 0}, {0x2d6, 12344}, {0x160, 0}, {0x162, 12700}, {0x164, 3763},
    {0x166, 33023}, {0x168, 24527}, {0x2c8, 0}, {0x2ca, 18800}, {0x18a, 192}, {0x192, 192},
}};
constexpr std::array<SynthWrite, 16> cave_start{{
    {0x170, 6867}, {0x172, 0}, {0x174, 1881}, {0x176, 46335}, {0x178, 24527},
    {0x2d4, 0}, {0x2d6, 10240}, {0x160, 0}, {0x162, 6867}, {0x164, 1881},
    {0x166, 46335}, {0x168, 24527}, {0x2c8, 1}, {0x2ca, 13288}, {0x18a, 192}, {0x192, 192},
}};
constexpr std::array<SynthWrite, 25> qv_start{{
    {0x170, 2032}, {0x172, 0}, {0x174, 3763}, {0x176, 34815}, {0x178, 24521},
    {0x2d4, 5}, {0x2d6, 10304}, {0x160, 0}, {0x162, 2032}, {0x164, 3763},
    {0x166, 34815}, {0x168, 24521}, {0x2c8, 5}, {0x2ca, 14080},
    {0x150, 1262}, {0x152, 1858}, {0x154, 4741}, {0x156, 34559}, {0x158, 52715},
    {0x2bc, 2}, {0x2be, 58640}, {0x18a, 224}, {0x192, 224}, {0x18e, 32}, {0x196, 32},
}};
// First chord of the original restart after game gain 72 on all MIDI channels.
constexpr auto qv_restart_with_channel_gain = [] {
    auto writes = qv_start;
    for (auto &[address, value] : writes) {
        switch (address) {
        case 0x170: case 0x162: value = 1127; break;
        case 0x150: value = 700; break;
        case 0x152: value = 1030; break;
        }
    }
    return writes;
}();

// The same ENV_CAVE01 instruments through modsein's direct note port. The
// original command requests volume 100 and pan 84 over 42 milliseconds.
constexpr std::array<std::array<unsigned, 4>, 11> direct_levels{{
    {7053, 0, 0, 7053}, {6782, 847, 6782, 2331}, {6510, 1627, 6510, 4373},
    {6239, 2437, 6239, 6239}, {5968, 3077, 5968, 8019}, {5696, 3649, 5696, 9523},
    {5425, 4238, 5425, 0}, {5153, 4669, 5153, 1690}, {4653, 4882, 4882, 3203},
    {4042, 4882, 4882, 4805}, {3356, 4882, 3356, 4882},
}};

constexpr std::size_t audible_batches = 32;
using Pcm = std::vector<std::int16_t>;
void compare(const char *name, const Pcm &expected, const Pcm &actual);

Pcm baseline(const seq::BankAsset &asset, std::span<const SynthWrite> registers, unsigned key_mask = 192) {
    clock_now = next_tick = 0;
    spu2::reset();
    spu2::reset_cinematic_audio();
    spu2::set_native_sequence_input(nullptr);
    const auto pack = resource(asset.archive);
    for (unsigned off = 0; off < asset.body.bytes; off += 2) {
        const auto at = asset.body.offset + off;
        spu2::ram()[0x2800 + off/2] = unsigned(pack[at]) | (unsigned(pack[at + 1]) << 8);
    }
    const auto reg = [](unsigned address, unsigned value) {
        spu2::write(0x1f900000 + address, value, 2);
    };
    for (const auto &write : registers) reg(write.address, write.value);
    reg(0x1a2, key_mask);
    Pcm pcm;
    spu2::set_sink([&](const std::int16_t *samples, std::size_t frames) {
        pcm.insert(pcm.end(), samples, samples + frames * 2);
    });
    for (unsigned batch = 0; batch < audible_batches; ++batch) {
        clock_now = next_tick;
        tick_handler({kernel::kJobSpuTick});
    }
    spu2::set_sink({});
    return pcm;
}

// The reference now captures the final stereo sink. Apply CORE0's
// original master volume independently to the native sequencer bus.
std::int16_t output_pcm(std::int32_t sample) {
    return static_cast<std::int16_t>(std::clamp<std::int64_t>((std::int64_t(sample) * 32766) >> 15, -32768, 32767));
}

Pcm native(unsigned bank, unsigned port, unsigned first_quantum, bool effect, unsigned gain = 125) {
    seq::Player player;
    player.reset(0);
    player.instrument(port, bank);
    if (effect) {
        player.bind_effect(port, bank);
        require(player.play_effect(port, 0, 0, 0) == 0, "first qseS handle");
    } else {
        player.bind_midi(port, bank);
        player.set_group_gain(port, gain);
        require(player.play_midi(port, 0), "start authored MIDI track");
    }
    const auto start = (first_quantum * seq::cycles_per_quantum + 767) / 768;
    const auto frames = start + audible_batches * 32;
    Pcm pcm;
    for (std::size_t i = 0; i < frames; ++i) {
        std::int32_t dry[2][1][2]{}, wet[2][1][2]{};
        player.render(i * 768, {{dry[0], dry[1]}, {wet[0], wet[1]}}, 1);
        if (i < start) {
            require(!dry[0][0][0] && !dry[0][0][1] && !dry[1][0][0] && !dry[1][0][1], "note started too early");
        } else {
            require(!dry[1][0][0] && !dry[1][0][1], "original first pair belongs to core 0");
            for (unsigned channel = 0; channel < 2; ++channel)
                pcm.push_back(output_pcm(dry[0][0][channel]));
        }
        if (effect && i == start) {
            require(!player.effect_running(port, 0), "authored SYSTEM status ends in the launch quantum");
            player.stop_effect(port, 0, false);
        }
    }
    return pcm;
}

void qv_lifecycle() {
    constexpr auto quantum_cycles = seq::cycles_per_quantum;
    constexpr auto sample_cycles = 768;
    constexpr auto start = 64 * quantum_cycles;
    constexpr auto command_stop = 220 * quantum_cycles + 13 * sample_cycles;
    constexpr auto stop = 221 * quantum_cycles;
    constexpr auto command_restart = 320 * quantum_cycles + 13 * sample_cycles;
    constexpr auto restarted_note = 384 * quantum_cycles;
    constexpr auto command_finish = 650 * quantum_cycles + 13 * sample_cycles;
    constexpr auto finish = 651 * quantum_cycles;
    seq::Player player, uninterrupted, volume_changed;
    for (auto *p : {&player, &uninterrupted, &volume_changed}) {
        p->reset(0);
        p->instrument(0, 0);
        p->bind_midi(0, 0);
        p->set_group_gain(0, 75);
        require(p->play_midi(0, 0), "start original QV score");
    }

    Pcm first_chord, restarted_chord, quiet_chord;
    bool differs_after_stop = false, differs_after_gain = false, differs_after_channel_gain = false;
    std::uint64_t last = 0;
    for (std::uint64_t cycle = 0; cycle != sample_cycles * (719 * quantum_cycles / sample_cycles);
         cycle += sample_cycles) {
        constexpr auto volume_command = 180 * quantum_cycles + 13 * sample_cycles;
        constexpr auto volume_restore = 187 * quantum_cycles + 13 * sample_cycles;
        constexpr auto channel_command = 194 * quantum_cycles + 13 * sample_cycles;
        if (last < volume_command && cycle >= volume_command)
            volume_changed.set_group_gain_at(0, 37, cycle);
        if (last < volume_restore && cycle >= volume_restore)
            volume_changed.set_group_gain_at(0, 75, cycle);
        if (last < channel_command && cycle >= channel_command) {
            for (unsigned channel = 0; channel < 16; ++channel)
                volume_changed.set_midi_channel_gain_at(0, channel, 72, cycle);
        }
        if (last < command_stop && cycle >= command_stop) {
            player.stop_midi_at(0, cycle);
            volume_changed.stop_midi_at(0, cycle);
            require(!player.port(0).midi.active, "stop cancels the authored MIDI timeline");
            ps2::state::Writer checkpoint;
            player.state(checkpoint);
            player.reset(cycle);
            ps2::state::Reader restore(checkpoint.out.data(), checkpoint.out.size());
            player.state(restore);
        }
        if (last < command_restart && cycle >= command_restart) {
            require(player.play_midi(0, cycle), "restart QV score from the first authored event");
            require(volume_changed.play_midi(0, cycle), "restart QV with game channel gain");
        }
        if (last < command_finish && cycle >= command_finish) {
            player.release_port_notes_at(0, cycle);
            player.stop_midi_at(0, cycle);
            // Preparing a different BGM no longer owns these releasing voices.
            player.bind_midi(0, seq::no_bank);
        }
        std::int32_t dry[2][1][2]{}, wet[2][1][2]{}, continuous[2][1][2]{};
        player.render(cycle, {{dry[0], dry[1]}, {wet[0], wet[1]}}, 1);
        uninterrupted.render(cycle, {{continuous[0], continuous[1]}, {wet[0], wet[1]}}, 1);
        if (quiet_chord.size() < audible_batches * 64) {
            std::int32_t volume[2][1][2]{};
            volume_changed.render(cycle, {{volume[0], volume[1]}, {wet[0], wet[1]}}, 1);
            const auto differs = volume[0][0][0] != continuous[0][0][0] ||
                                 volume[0][0][1] != continuous[0][0][1];
            if (cycle < 181 * quantum_cycles)
                require(!differs, "QV gain changed before the driver applied it");
            else if (cycle < 182 * quantum_cycles)
                differs_after_gain |= differs;
            if (cycle >= channel_command && cycle < 195 * quantum_cycles)
                require(!differs, "QV game channel gain changed before the driver applied it");
            if (cycle >= 195 * quantum_cycles && cycle < 196 * quantum_cycles)
                differs_after_channel_gain |= differs;
            if (cycle >= restarted_note) {
                for (auto sample : volume[0][0]) quiet_chord.push_back(output_pcm(sample));
            }
        }
        if (cycle < stop) {
            require(dry[0][0][0] == continuous[0][0][0] && dry[0][0][1] == continuous[0][0][1] &&
                    dry[1][0][0] == continuous[1][0][0] && dry[1][0][1] == continuous[1][0][1],
                    "QV voices changed before the original stop quantum");
        } else if (cycle < 230 * quantum_cycles) {
            differs_after_stop |= dry[0][0][0] != continuous[0][0][0] || dry[0][0][1] != continuous[0][0][1];
        }
        if (cycle >= 380 * quantum_cycles && cycle < restarted_note) {
            require(!dry[0][0][0] && !dry[0][0][1] && !dry[1][0][0] && !dry[1][0][1],
                    "QV restarted before the first authored chord");
        }
        if (cycle >= finish + 16 * quantum_cycles) {
            require(!dry[0][0][0] && !dry[0][0][1] && !dry[1][0][0] && !dry[1][0][1],
                    "QV voices outlived their authored fast release");
        }
        for (auto [onset, pcm] : {std::pair{start, &first_chord}, std::pair{restarted_note, &restarted_chord}}) {
            if (cycle >= onset && pcm->size() < 1024) {
                for (auto sample : dry[0][0]) pcm->push_back(std::clamp(sample, -32768, 32767));
            }
        }
        last = cycle;
    }
    require(differs_after_stop, "QV key-off had no audible effect in the original quantum");
    require(differs_after_gain, "QV gain change had no audible effect in the original quantum");
    require(differs_after_channel_gain, "QV channel gain had no audible effect in the original quantum");
    require(first_chord == restarted_chord, "QV restart changed the original chord");
    compare("QV restart with game channel gain",
            baseline(seq::bank_assets[0], qv_restart_with_channel_gain, 224), quiet_chord);
}

void qv_reverb() {
    spu2::reset();
    spu2::reset_cinematic_audio();
    spu2::set_sequence_reverb_depth(0, 7680);
    require(!spu2::sequence_studio_reverb(0), "cold mixer claims Studio Large");
    spu2::set_sequence_studio_reverb(0);
    require(spu2::sequence_studio_reverb(0), "QV failed to install Studio Large");
    require(spu2::read(0x1f900764, 2) == 0, "new preset did not zero original wet depth");
    const auto ring = (spu2::read(0x1f9002e0, 2) << 16) | spu2::read(0x1f9002e2, 2);
    spu2::set_sequence_reverb_depth(0, 7680);
    spu2::ram()[ring] = 257;
    spu2::set_sequence_studio_reverb(0);
    require(spu2::ram()[ring] == 257 && spu2::read(0x1f900764, 2) == 7680,
            "restarting QV erased the wet tail or its depth");
    spu2::write(0x1f9002e6, 0, 2);
    require(!spu2::sequence_studio_reverb(0), "competing mixer preset was misidentified");
    spu2::set_sequence_studio_reverb(0);
    require(spu2::ram()[ring] == 0 && spu2::read(0x1f900764, 2) == 0,
            "returning to Studio Large retained another effect's work area");
}

void cinematic_mixer_lifecycle() {
    constexpr unsigned base = 0x1f900000;
    const auto reg = [=](unsigned offset) { return spu2::read(base + offset, 2); };
    const auto write = [=](unsigned offset, unsigned value) { spu2::write(base + offset, value, 2); };
    spu2::reset();
    spu2::reset_cinematic_audio();
    write(0x7c0, 0xc13a);
    write(0x7c6, 0x9902);
    write(0x7c8, 0);
    spu2::configure_game_mixer(true);
    require(reg(0x7c0) == 0xc032 && reg(0x7c6) == 0x0900 && reg(0x7c8) == 0x0200,
            "authored analogue output routing");
    for (unsigned core = 0; core < 2; ++core) {
        const auto banks = core * 0x400;
        const auto volumes = core * 0x28;
        require(reg(0x33c + banks) == (core == 0 ? 8u : 0u), "authored game reverb end");
        require(reg(0x2e0 + banks) == (core == 0 ? 8u : 0u) &&
                reg(0x2e2 + banks) == 0xfff8, "off mode work address");
        require((reg(0x19a + banks) & 0x80) != 0, "game enables both effect mixers");
        for (auto off : {0x2ee, 0x2f2, 0x30e, 0x312})
            require(reg(off + banks) == 4, "authored off mode tap");
        for (auto off : {0x760, 0x762, 0x764, 0x766})
            require(reg(off + volumes) == 0x3fff, "authored game mixer level");
        spu2::set_sequence_studio_reverb(core);
    }

    write(0x764, 7680);
    write(0x766, 7424);
    write(0x78c, 10240);
    write(0x78e, 9984);
    auto *const ram = spu2::ram();
    constexpr unsigned first_room = 0x8c810, second_room = 0xc810;
    ram[first_room - 1] = ram[second_room - 1] = 17;
    ram[first_room] = ram[second_room] = 258;
    ram[0x90000] = ram[0x10000] = 35;
    spu2::begin_cinematic_audio();
    require(!(reg(0x19a) & 0x80) && !(reg(0x59a) & 0x80), "movie disables both effect mixers");
    require(!reg(0x764) && !reg(0x766) && !reg(0x78c) && !reg(0x78e), "movie mutes both wet paths");
    write(0x790, 0x289a);

    ps2::state::Writer checkpoint;
    spu2::state(checkpoint);
    spu2::cinematic_audio_state(checkpoint);
    spu2::reset();
    spu2::reset_cinematic_audio();
    ps2::state::Reader restore(checkpoint.out.data(), checkpoint.out.size());
    spu2::state(restore);
    spu2::cinematic_audio_state(restore);
    spu2::end_cinematic_audio(true);
    require(spu2::sequence_studio_reverb(0) && !spu2::sequence_studio_reverb(1),
            "only core 0 recovers the original cinematic snapshot");
    require(reg(0x764) == 7680 && reg(0x766) == 7424, "saved stereo wet depth restored");
    require(reg(0x78c) == 0x3fff && reg(0x78e) == 0x3fff, "core 1 keeps the game defaults");
    require(reg(0x790) == 0x289a, "cinematic audio leaves independent input routing alone");
    require(!ram[first_room] && !ram[second_room], "movie restore clears both reverb work areas");

    ram[first_room] = ram[second_room] = 258;
    spu2::clear_game_reverb_work();
    require(!ram[first_room] && !ram[second_room], "stage clear resets both Studio Large areas");
    require(ram[first_room - 1] == 17 && ram[second_room - 1] == 17 &&
            ram[0x90000] == 35 && ram[0x10000] == 35, "stage clear preserves adjacent sound RAM");
}

void release_slot_fifo() {
    seq::Banks banks;
    seq::ActiveVoices voices;
    seq::NoteVoice note;
    note.bank = 6;
    note.priority = 511;
    seq::VoiceParameters audible{1881, 46335, 24527, 14650, 0, 0x13};
    auto silent = audible;
    silent.left_gain = 0;
    require(voices.start(banks, note, audible, 0), "start original audible voice");
    note.port = note.group = 1;
    for (unsigned i = 1; i + 1 < seq::ActiveVoices::capacity[0]; ++i)
        require(voices.start(banks, note, silent, 0), "fill assigned voice slots");

    const auto heard = [&](unsigned frames) {
        std::int32_t dry[2][128][2]{}, wet[2][128][2]{};
        voices.render(banks, {{dry[0], dry[1]}, {wet[0], wet[1]}}, frames);
        return std::ranges::any_of(dry[0], [](const auto &frame) { return frame[0] != 0; });
    };
    require(heard(128), "missing initial PCM");
    voices.prepare_port_release(0);
    note.port = note.group = 2;
    note.priority = 1;
    require(voices.start(banks, note, silent, 0), "use the previously free slot first");
    require(heard(8), "previously free slot reused the audible tail");

    ps2::state::Writer checkpoint;
    voices.state(checkpoint, banks);
    voices.clear();
    ps2::state::Reader restore(checkpoint.out.data(), checkpoint.out.size());
    voices.state(restore, banks);
    voices.release_prepared_port(0);
    note.port = note.group = 3;
    require(voices.start(banks, note, silent, 0), "reuse the returned slot regardless of old priority");
    require(!heard(8), "returned slot kept mixing after a replacement used it");
}

std::pair<Pcm, Pcm> direct_note(bool move_at_start=false) {
    const auto bank = seq::read_audio_bank(seq::bank_assets[6]);
    std::array<seq::Voice, 2> reference;
    seq::Player player;
    player.reset(0);
    player.instrument(10, 6);
    player.set_group_gain(10, 125);
    player.play_note(10, 1, 0, 60, 120, 64, 0);
    const unsigned ramp_start=move_at_start?1:7;
    if(move_at_start) {
        player.move_note(10,1,0,60,100,84,42,12,0);
        // Restore the queued key-on and modulation before either is audible.
        ps2::state::Writer checkpoint;
        player.state(checkpoint);
        player.reset(0);
        ps2::state::Reader restore(checkpoint.out.data(),checkpoint.out.size());
        player.state(restore);
    }
    Pcm expected, actual;
    unsigned quantum = 0;
    for (std::uint64_t time = 0; time / seq::cycles_per_quantum < 24; time += 768) {
        const auto now = time / seq::cycles_per_quantum;
        if (now > quantum) {
            quantum = now;
            if (quantum == 1) {
                reference[0].start(bank.instruments.blocks(0), {1881, 46335, 24527, 14650, 0, 3});
                reference[1].start(bank.instruments.blocks(1), {1881, 46335, 24527, 0, 14650, 3});
            }
            if (!move_at_start && quantum == 6) player.move_note(10, 1, 0, 60, 100, 84, 42, 12, time);
            if (quantum >= ramp_start && quantum < ramp_start+direct_levels.size()) {
                const auto &gain = direct_levels[quantum-ramp_start];
                reference[0].update(1881, gain[0] * 2, gain[1] * 2);
                reference[1].update(1881, gain[2] * 2, gain[3] * 2);
            }
            if (quantum == 10) {
                ps2::state::Writer checkpoint;
                player.state(checkpoint);
                player.reset(time);
                ps2::state::Reader restore(checkpoint.out.data(), checkpoint.out.size());
                player.state(restore);
            }
            if (quantum == 20) player.stop_note(10, 1, 0, 60, time);
            if (quantum == 21)
                for (auto &voice : reference) voice.release();
        }
        std::int32_t old_dry[1][2]{}, old_wet[1][2]{};
        for (unsigned side = 0; side < 2; ++side)
            reference[side].mix(bank.instruments.blocks(side), old_dry, old_wet, 1);
        std::int32_t dry[2][1][2]{}, wet[2][1][2]{};
        player.render(time, {{dry[0], dry[1]}, {wet[0], wet[1]}}, 1);
        for (unsigned side = 0; side < 2; ++side) {
            expected.push_back(std::clamp(old_dry[0][side], -32768, 32767));
            actual.push_back(std::clamp(dry[0][0][side], -32768, 32767));
        }
    }
    return {expected, actual};
}

void compare(const char *name, const Pcm &expected, const Pcm &actual) {
    require(expected.size() == actual.size(), "PCM size");
    require(std::ranges::any_of(expected, [](int sample) { return sample != 0; }), "silent oracle");
    std::size_t differences = 0;
    int peak = 0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        if (actual[i] != expected[i] && differences++ < 10)
            std::cerr << name << " PCM sample " << i << ": " << expected[i] << " != " << actual[i] << '\n';
        peak = std::max(peak, std::abs(int(actual[i]) - expected[i]));
    }
    std::cout << name << ' ' << actual.size() << " samples, " << differences << " differences, peak " << peak << '\n';
    require(!differences, "mismatching original PCM");
}

}

namespace ps2::disc {
std::weak_ptr<const std::vector<std::uint8_t>> last_archive;
std::uint64_t mount_revision() { return 1; }
AssetBytes named_resource(std::string_view name, std::size_t maximum) {
    auto bytes = std::make_shared<const std::vector<std::uint8_t>>(resource(name));
    last_archive=bytes;
    return bytes->size() <= maximum ? bytes : nullptr;
}
}

namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16]{};
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) { std::abort(); }
}

namespace ps2::iop::hw {
void dma_progress(unsigned, std::uint32_t) {}
void raise_interrupt(unsigned) {}
}

namespace ps2::iop::kernel {
std::uint64_t now() { return clock_now; }
void register_job(std::uint32_t kind, JobHandler h) {
    if (kind == kJobSpuTick) tick_handler = h;
}
void schedule(std::uint64_t at, const Job &job) {
    if (job.kind == kJobSpuTick) next_tick = at;
}
}

int main(int argc, char **argv) try {
    require(argc == 2, "extract original audio fixture packs first");
    directory = argv[1];
    for (const auto &asset : seq::bank_assets) {
        const auto bank=seq::read_audio_bank(asset);
        const auto archive=ps2::disc::last_archive.lock();
        require(bool(archive),"sample bank lost its archive owner");
        require(bank.instruments.blocks(0).bytes.data()==archive->data()+asset.body.offset,
                "sample bank duplicated its installed waveform");
    }
    require(ps2::disc::last_archive.expired(),"archive survived its final bank lease");
    compare("SYSTEM", baseline(seq::bank_assets[5], system_start), native(5, 4, 1, true));
    compare("ENV_CAVE01", baseline(seq::bank_assets[6], cave_start), native(6, 2, 36, false));
    compare("QV_CHIKAKU", baseline(seq::bank_assets[0], qv_start, 224), native(0, 0, 64, false, 75));
    qv_lifecycle();
    qv_reverb();
    cinematic_mixer_lifecycle();
    release_slot_fifo();
    const auto [direct_expected, direct_actual] = direct_note();
    compare("ENV direct note", direct_expected, direct_actual);
    const auto [queued_expected, queued_actual]=direct_note(true);
    compare("ENV direct note queued modulation",queued_expected,queued_actual);
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
