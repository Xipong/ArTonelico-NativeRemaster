// Real wet mixer -> PCM sink -> cold save/load, with isolated backing memory.
#include "iop/at1_spu_mixer.hpp"
#include "iop/spu2.cpp"
#include "spu2_clock_fixture.hpp"
#include <array>
#include <chrono>
#include <string_view>

namespace fixture {
unsigned checks{}, failed{};
void check(bool ok, const char *name) {
    ++checks;
    if (!ok) { ++failed; std::printf("FAIL %s\n", name); }
}
}
namespace {
namespace spu = ps2::iop::spu2;
using fixture::reg;
void reg32(unsigned off, unsigned value) { reg(off, value >> 16); reg(off + 2, value & 0xffff); }
void configure() {
    fixture::reset();
    spu::reset_cinematic_audio();
    for (unsigned core = 0; core < 2; ++core) {
        const auto base = core * 0x400;
        const auto master = 0x760 + core * 0x28;
        const auto bank = 0x4000 + core * 0x1000;
        spu::ram()[bank] = 0x0342;
        for (unsigned i = 1; i < 8; ++i) spu::ram()[bank + i] = std::uint16_t(0x1739 * i + core * 0x4732);
        reg(base, 0x3fff); reg(base + 2, core ? 0x7fff : 0x3000);
        reg(base + 4, 0x1001 + core * 0x345); reg(base + 6, 0x00ff); reg(base + 8, 0x1fc0);
        reg32(base + 0x1c0, bank);
        reg(base + 0x18c, 1); reg(base + 0x194, 1); // voice zero, wet only
        reg(base + 0x19a, 0x80); reg(base + 0x198, 0x300);
        reg32(base + 0x2e0, core ? 0xe0000 : 0xc0000); reg(base + 0x33c, core ? 0xe : 0xc);
        constexpr unsigned offsets[22] = {5, 11, 0x40, 0x80, 0x40, 0x80, 0x44, 0x84,
            0x41, 0x81, 0xc0, 0x100, 0xc0, 0x100, 0xc4, 0x104, 0xc1, 0x101, 0x140, 0x180, 0x1c0, 0x200};
        for (unsigned i = 0; i < 22; ++i) reg32(base + 0x2e4 + i * 4, offsets[i]);
        constexpr unsigned volumes[10] = {0x6000, 0x4000, 0x1000, 0x0800, 0x0400,
                                           0x3000, 0x2800, 0x3800, 0x7fff, 0x7fff};
        for (unsigned i = 0; i < 10; ++i) reg(master + 0x14 + i * 2, volumes[i]);
        reg(master + 4, 0x3fff); reg(master + 6, 0x3fff);
        reg(base + 0x1a0, 1);
    }
}
std::vector<std::uint8_t> save() {
    ps2::state::Writer state; spu::state(state); state.tag("after"); return state.out;
}
void load(const std::vector<std::uint8_t> &data) {
    ps2::state::Reader state(data.data(), data.size()); spu::state(state); state.tag("after");
    fixture::pcm.clear();
    fixture::next = spu::g_next_tick;
}
void continuation() {
    configure(); fixture::advance(3);
    const auto first = fixture::pcm;
    fixture::check(std::any_of(first.begin(), first.end(), [](auto x) { return x != 0; }), "fixture drives audible wet output from both cores");
    configure(); fixture::advance(3);
    fixture::check(fixture::pcm == first, "reset removes previous reverb interpolation tail");
    for (unsigned before : {1u, 7u, 19u}) {
        configure(); fixture::advance(before);
        const auto checkpoint = save();
        fixture::pcm.clear(); fixture::advance(5); const auto expected = fixture::pcm;
        const auto expected_state = save();
        configure(); load(checkpoint); fixture::advance(5);
        fixture::check(fixture::pcm == expected, "cold restore resumes both wet PCM channels sample-exactly");
        fixture::check(save() == expected_state, "wet continuation preserves complete state and following section framing");
    }
}
// Two cascaded all-pass delays with zero gains expose the old second-delay
// cells directly. Test the actual RAM reader/writer, including a ring which
// is not a power of two, an address that wraps at 32 bits and a wrapped batch.
void delayed_cells() {
    constexpr unsigned size = 67, start = 0x10000 - size;
    configure();
    fixture::advance(1); // reprogram an already-running room
    reg32(0x2e0, start); reg(0x33c, 0);
    for (unsigned i = 0; i < 10; ++i) reg(0x760 + 0x14 + 2*i, 0);
    for (unsigned i = 0; i < 22; ++i) reg32(0x2e4 + 4*i, 0);
    reg32(0x2e4 + 4*spu::kApf2Size, 135);  // delay of one word
    reg32(0x2e4 + 4*spu::kApf2LDst, 0xffffffffu);
    reg32(0x2e4 + 4*spu::kApf2RDst, 30);
    for (unsigned i = 0; i < size; ++i) spu::ram()[start+i] = 100+i;
    std::int32_t in[spu::kBatch][2]{}, out[spu::kBatch][2]{}, last[2]{};
    // At 66: left tap offset is 0xffffffff + (67-1) -> 65 (u32).
    // Right offset is 29. The next right tap reads back the zero that
    // the previous step just wrote at ring position 29.
    const auto check_cells = [&] {
        spu::run_reverb(spu::g_cores[0], size-1, in, out, last);
        fixture::check(out[1][0] == 164 && out[1][1] == 128 &&
                       out[3][0] == 165 && out[3][1] == 0,
                       "all-pass delay wraps its authored address before the physical ring");
    };
    const auto saved = save();
    check_cells();
    reg32(0x2e0, start+2);
    reg32(0x2e4 + 4*spu::kApf2LDst, 5);
    fixture::advance(1);
    load(saved);
    check_cells();
}
// A work-area clear must also revoke the interpolator's preceding wet sample.
// Prime the real filter from a nonzero room, clear it through the production
// transition, then supply silence and observe the resulting wet PCM.
void cleared_work_has_no_tail() {
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
        const unsigned core = scenario == 1 ? 1 : 0;
        configure();
        spu::configure_game_mixer(true);
        spu::set_sequence_studio_reverb(core);
        const auto start = core == 0 ? 0x8c810u : 0xc810u;
        std::fill_n(spu::ram() + start, 0x37f0u, 12000);
        std::int32_t in[spu::kBatch][2]{}, out[spu::kBatch][2]{};
        spu::run_reverb(spu::g_cores[core], 0, in, out, spu::g_reverb_history[core]);
        fixture::check(out[spu::kBatch-1][0] != 0 || out[spu::kBatch-1][1] != 0,
                       "fixture primes a nonzero preceding wet sample");
        if (scenario == 2) {
            spu::begin_cinematic_audio();
            spu::end_cinematic_audio(true);
        } else {
            spu::clear_game_reverb_work();
        }
        spu::run_reverb(spu::g_cores[core], spu::kBatch / 2, in, out, spu::g_reverb_history[core]);
        fixture::check(std::ranges::all_of(out, [](const auto &frame) {
                           return frame[0] == 0 && frame[1] == 0;
                       }), "cleared room produces silence including its first interpolated sample");
    }
}
// Optional timing for the real two-core mixer and sink, not the audio device.
// Keep out of the default test run. Include the same fixture in both builds.
void benchmark() {
    using namespace std::chrono;
    configure();
    fixture::pcm.reserve(2000 * spu::kBatch * 2);
    fixture::advance(1000);
    std::array<double,21> times;
    std::uint64_t checksum = 0;
    for (auto &us : times) {
        fixture::pcm.clear();
        const auto start = steady_clock::now();
        fixture::advance(2000);
        us = duration<double,std::micro>(steady_clock::now()-start).count()/2000;
        for (auto sample : fixture::pcm) checksum = checksum*31 + std::uint16_t(sample);
    }
    std::sort(times.begin(),times.end());
    std::printf("two-core wet SPU tick (32 stereo frames), median_us=%.4f checksum=%llu\n",
                times[times.size()/2], static_cast<unsigned long long>(checksum));
}
void checkpoint() {
    configure(); fixture::advance(9);
    spu::g_cores[0].statx_settling = 7;
    auto &voice = spu::g_cores[0].voices[0];
    const auto current = voice.current;
    const auto last = voice.block_end[current];
    // Overwrite a decoded header without advancing the voice. Restoring
    // must keep its latched end bit, not read the new DMA data early.
    spu::ram()[voice.block[current]] = last ? 0u : 0x100u;
    const auto bytes = save();
    configure();
    load(bytes);
    fixture::check(voice.current == current && voice.block_end[current] == last,
                   "restore preserves the decoded lookahead after SPU RAM changes");
    fixture::check(spu::g_cores[0].statx_settling == 7 && save() == bytes, "SPU2 register and mixer state round trip");
    for (const auto size : {8u + spu::kRamWords * 2u, 8u + spu::kRamWords * 2u + 288u}) {
        bool rejected = false;
        try { load({bytes.begin(), bytes.begin() + size}); } catch (const std::runtime_error &) { rejected = true; }
        fixture::check(rejected, "truncated voice and reverb histories are rejected");
    }
}
}
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "bench-wet") { benchmark(); return 0; }
    delayed_cells();
    continuation();
    cleared_work_has_no_tail();
    if (argc == 1) checkpoint();
    std::printf("native wet-state contract: %u/%u passed\n", fixture::checks - fixture::failed, fixture::checks);
    return fixture::failed ? 1 : 0;
}
