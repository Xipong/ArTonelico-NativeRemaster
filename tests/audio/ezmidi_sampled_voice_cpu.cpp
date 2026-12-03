#include "iop/at1_sequence_player.hpp"
#include "iop/spu2.cpp"
#include "ps2/disc.hpp"
#include "ps2/state.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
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

Pcm baseline(const seq::BankAsset &asset, const std::array<SynthWrite, 16> &registers) {
    clock_now = next_tick = 0;
    spu2::reset();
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
    reg(0x1a2, 192);
    Pcm pcm;
    for (unsigned batch = 0; batch < audible_batches; ++batch) {
        clock_now = next_tick;
        tick_handler({kernel::kJobSpuTick});
        // Compare dry buses before the unchanged core output and master volume.
        const auto position = (clock_now / (32 * 768) % 16) * 32;
        for (unsigned i = 0; i < 32; ++i) {
            pcm.push_back(static_cast<std::int16_t>(spu2::ram()[0x1000 + position + i]));
            pcm.push_back(static_cast<std::int16_t>(spu2::ram()[0x1200 + position + i]));
        }
    }
    return pcm;
}

Pcm native(unsigned bank, unsigned port, unsigned first_quantum, bool effect) {
    seq::Player player;
    player.reset(0);
    player.instrument(port, bank);
    if (effect) {
        player.bind_effect(port, bank);
        require(player.play_effect(port, 0, 0, 0) == 0, "first qseS handle");
    } else {
        player.bind_midi(port, bank);
        player.set_group_gain(port, 125);
        require(player.play_midi(port, 0), "start authored environment track");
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
                pcm.push_back(std::clamp(dry[0][0][channel], -32768, 32767));
        }
        if (effect && i == start) {
            require(!player.effect_running(port, 0), "authored SYSTEM status ends in the launch quantum");
            player.stop_effect(port, 0, false);
        }
    }
    return pcm;
}

std::pair<Pcm, Pcm> direct_note() {
    const auto bank = seq::read_audio_bank(seq::bank_assets[6]);
    std::array<seq::Voice, 2> reference;
    seq::Player player;
    player.reset(0);
    player.instrument(10, 6);
    player.set_group_gain(10, 125);
    player.play_note(10, 1, 0, 60, 120, 64, 0);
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
            if (quantum == 6) player.move_note(10, 1, 0, 60, 100, 84, 42, 12, time);
            if (quantum >= 7 && quantum <= 17) {
                const auto &gain = direct_levels[quantum - 7];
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
std::uint64_t mount_revision() { return 1; }
std::uint32_t named_resource(std::string_view name, std::size_t maximum, std::vector<std::uint8_t> *output) {
    *output = resource(name);
    return output->size() <= maximum ? static_cast<std::uint32_t>(output->size()) : 0u;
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
    for (const auto &asset : seq::bank_assets) (void)seq::read_audio_bank(asset);
    compare("SYSTEM", baseline(seq::bank_assets[5], system_start), native(5, 4, 1, true));
    compare("ENV_CAVE01", baseline(seq::bank_assets[6], cave_start), native(6, 2, 36, false));
    const auto [direct_expected, direct_actual] = direct_note();
    compare("ENV direct note", direct_expected, direct_actual);
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
