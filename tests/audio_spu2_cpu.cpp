// CPU-only: real SPU2 registers -> ADPCM/ADMA -> mixer -> production PCM sink.
// Only the scheduler, interrupt delivery and IOP backing memory are fixtures.
#include "audio/spu2_clock_fixture.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace fixture {
int checks = 0, failed = 0;
void check(bool ok, const char *name) {
    ++checks;
    if (!ok) ++failed;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
}
}
namespace {
namespace spu = ps2::iop::spu2;
using fixture::reg;
using fixture::reset;
void voices(unsigned count, bool negative, unsigned core = 0, bool wet = false) {
    const unsigned base = core * 0x400;
    const unsigned start = 0x4000 + core * 0x1000;
    auto *ram = spu::ram();
    ram[start] = 0x0300; // filter 0, shift 0, end+repeat: a constant, looping ADPCM block
    for (unsigned i = 1; i < 8; ++i) ram[start + i] = negative ? 0x9999 : 0x7777;
    for (unsigned i = 0; i < count; ++i) {
        reg(base + i * 16, 0x3fff); reg(base + i * 16 + 2, 0x3fff);
        reg(base + i * 16 + 4, 0x1000); // original pitch, not a speed workaround
        reg(base + i * 16 + 6, 0x00ff); reg(base + i * 16 + 8, 0x1fc0);
        reg(base + 0x1c0 + i * 12, start >> 16); reg(base + 0x1c2 + i * 12, start & 0xffff);
    }
    const unsigned mask = (1u << count) - 1;
    for (unsigned off : {0x188u, 0x190u, 0x18cu, 0x194u}) {
        reg(base + off, mask & 0xffff); reg(base + off + 2, mask >> 16);
    }
    if (wet) {
        reg(base + 0x19a, 0x80); reg(base + 0x198, 0x300);
        // A valid small reverb ring, with full input/IIR gain. The CPU sanitizer
        // must see the wide wet accumulator too, not only the final master mix.
        reg(base + 0x2e0, 0x0e); reg(base + 0x2e2, 0); reg(base + 0x33c, 0x0e);
        reg(0x760 + core * 0x28 + 0x14, 0x7fff);
        reg(0x760 + core * 0x28 + 0x24, 0x8000);
        reg(0x760 + core * 0x28 + 0x26, 0x8000);
        reg(0x760 + core * 0x28 + 4, 0x3fff);
        reg(0x760 + core * 0x28 + 6, 0x3fff);
    }
    reg(base + 0x1a0, mask & 0xffff); reg(base + 0x1a2, mask >> 16);
}
}
int main() {
    using fixture::check;
    reset();
    reg(0x00a, 0x8001);
    check(spu::read(0x00a, 4) == 0x00008001u, "32-bit SPU2 reads keep adjacent signed and unsigned register halves independent");
    // No external PS2_* diagnostic knob may change this synthetic fixture.
    for (unsigned core : {0u, 1u}) for (bool negative : {false, true}) {
        reset(); voices(3, negative, core); fixture::advance();
        const int sample = fixture::pcm[40];
        std::printf("three-voice core=%u negative=%u sample=%d\n", core, negative, sample);
        check(sample == (negative ? -32768 : 32767), "over-range master mix saturates with the correct polarity, never wraps");
        check(fixture::pcm.size() == 64, "one 32-frame tick reaches the actual sink");
    }
    reset(); voices(24, false, 0, true); voices(24, true, 1, true);
    for (int i = 0; i < 20; ++i) fixture::advance();
    check(fixture::pcm.size() == 20 * 64, "48 voices and both active reverbs keep producing PCM");
    check(fixture::next == 21 * 32 * 768, "DSP does not change the IOP-to-PCM clock");

    reset();
    // Actual planar ADMA -> input gain -> master gain. Quiet paths must retain
    // existing integer rounding exactly; not every frame is over range.
    for (unsigned i = 0; i < 256; ++i) {
        const std::int16_t l = static_cast<std::int16_t>(int(i) * 97 - 12000), r = -l;
        std::memcpy(ps2::iop::g_ram + 0x10000 + i * 2, &l, 2);
        std::memcpy(ps2::iop::g_ram + 0x10200 + i * 2, &r, 2);
    }
    // Fill both banks first so that stale lead-in samples, an over-wide
    // clear or a write into the neighbouring core cannot look like silence.
    auto *const ram = spu::ram();
    constexpr std::uint16_t sentinel = 0x5aa5;
    std::fill_n(ram + 0x2000, 0x800, sentinel);
    reg(0x1b0, 1); spu::dma(0, 0x10000, 256, true, -1);
    bool planes = std::all_of(ram + 0x2400, ram + 0x2800, [](auto word) { return word == sentinel; });
    for (unsigned slot = 0; slot < 512; ++slot) for (unsigned ch = 0; ch < 2; ++ch) {
        const int input = ((int(slot) - 256) * 97 - 12000) * (ch ? -1 : 1);
        const auto expected = slot < 32 ? sentinel : slot < 256 ? 0 : std::uint16_t(input);
        planes &= ram[0x2000 + ch * 512 + slot] == expected;
    }
    check(planes, "ADMA pads only the current half and exposes the next stereo half before playback");
    for (int i = 0; i < 15; ++i) fixture::advance();
    bool exact = fixture::pcm.size() == 960 && std::all_of(fixture::pcm.begin(), fixture::pcm.begin() + 448, [](auto s) { return s == 0; });
    bool rings = true;
    for (unsigned i = 0; i < 256; ++i) for (unsigned ch = 0; ch < 2; ++ch) {
        const int input = (int(i) * 97 - 12000) * (ch ? -1 : 1);
        const int expected = ((input * 32767) >> 15) * 32766 >> 15;
        exact = exact && fixture::pcm[(224 + i) * 2 + ch] == expected;
        const unsigned slot = 256 + i + ch * 512;
        rings &= ram[slot] == std::uint16_t(input) && ram[0x800 + slot] == std::uint16_t(expected);
    }
    check(rings, "diagnostic rings expose raw ADMA and the first core's post-master output");
    check(exact, "ADMA channels, frame count and safe-range fixed-point rounding remain exact");
    ps2::state::Writer state; spu::state(state);
    const auto next_tick = fixture::next;
    fixture::advance(); const auto after = fixture::pcm;
    ps2::state::Reader restore(state.out.data(), state.out.size()); spu::state(restore);
    fixture::next = next_tick;
    fixture::pcm.resize(960); fixture::advance();
    check(fixture::pcm == after, "SPU2 state round-trips on the dry path");

    // Test a gain write into the already-running ADMA buffer, not a restart.
    reset();
    for (unsigned i = 0; i < 256; ++i) {
        const std::int16_t l = 0, r = -4000;
        std::memcpy(ps2::iop::g_ram + 0x10000 + i * 2, &l, 2);
        std::memcpy(ps2::iop::g_ram + 0x10200 + i * 2, &r, 2);
    }
    reg(0x1b0, 1); spu::dma(0, 0x10000, 256, true, -1);
    for (int i = 0; i < 9; ++i) fixture::advance();
    const int stream_full = fixture::pcm.back();
    reg(0x76e, 0); fixture::advance();
    const int stream_muted = fixture::pcm.back();
    reg(0x76e, 0x7fff); fixture::advance();
    check(stream_full < 0 && stream_muted == 0 && fixture::pcm.back() == stream_full,
          "ADMA input volume mutes and restores the next native PCM tick");
    check(fixture::next == 12 * 32 * 768 && fixture::pcm.size() == 11 * 64,
          "ADMA volume does not reset stream playback or alter PCM cadence");
    // Same voice producer, dry route, and sink, varying only the original
    // volume register. Use a known audible sample before the packet ends.
    for (unsigned gain : {0u, 0x0800u}) {
        reset(); voices(1, false);
        reg(0, gain); fixture::advance();
        check(fixture::pcm[41] > 0 && (gain ? fixture::pcm[40] > 0 : fixture::pcm[40] == 0),
              "voice volume controls only the addressed side of the PCM mix");
    }
    std::printf("spu2: %d/%d passed\n", fixture::checks - fixture::failed, fixture::checks);
    return fixture::failed ? 1 : 0;
}
