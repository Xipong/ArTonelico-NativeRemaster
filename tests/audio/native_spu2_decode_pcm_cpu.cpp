// Actual voice decoder, PCM input ring, and noise clocks against independent oracles.
#include "iop/spu2.cpp"
#include <array>
#include <limits>
#include <string_view>

namespace fixture {
unsigned checks{}, failed{};
void check(bool ok, const char *name) {
    ++checks;
    if (!ok) { ++failed; std::printf("FAIL %s\n", name); }
}
}
namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16]{};
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) {}
}
namespace ps2::iop::hw {
void dma_progress(unsigned, std::uint32_t) {} void raise_interrupt(unsigned) {} }
namespace ps2::iop::kernel {
std::uint64_t now() { return 0; }
void register_job(std::uint32_t, JobHandler) {}
void schedule(std::uint64_t, const Job &) {}
}
namespace {
namespace spu = ps2::iop::spu2;
namespace codec = ps2::audio::native_adpcm;
codec::Samples reference(const codec::Block &block, codec::History &history) {
    constexpr int filter[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};
    codec::Samples pcm{};
    const int index = std::min((block[0] >> 4) & 15, 4);
    for (unsigned i = 0; i < 28; ++i) {
        const auto bits = std::uint16_t(((block[1 + i / 4] >> ((i % 4) * 4)) & 15) << 12);
        const std::int32_t signed_sample = bits < 32768 ? bits : std::int32_t(bits) - 65536;
        const std::int64_t sample = (signed_sample >> (block[0] & 15)) +
            ((std::int64_t(history.recent) * filter[index][0] + std::int64_t(history.older) * filter[index][1] + 32) >> 6);
        history.older = history.recent;
        history.recent = static_cast<std::int32_t>(std::clamp<std::int64_t>(sample, -32768, 32767));
        pcm[i] = static_cast<std::int16_t>(history.recent);
    }
    return pcm;
}
void compare(unsigned id, unsigned header, codec::History initial) {
    codec::Block block{};
    block[0] = static_cast<std::uint16_t>(header);
    std::uint32_t random = 0x84d63fa1u ^ (id * 0x9e3779b9u);
    for (unsigned i = 1; i < block.size(); ++i) {
        random = random * 1664525u + 1013904223u;
        block[i] = static_cast<std::uint16_t>(random >> 16);
    }
    auto expected_history = initial;
    const auto expected = reference(block, expected_history);
    codec::Samples actual{};
    auto actual_history = initial;
    codec::decode(block, actual_history, actual);
    fixture::check(actual == expected && actual_history == expected_history, "host codec PCM and final predictors match scalar reference");

    // Both decoded lookahead halves, both cores and blocks crossing SPU RAM's
    // end exercise the real compatibility owner around the host-only codec.
    const unsigned at = (id & 1) ? spu::kRamWords - 1 - id % 7 : 0x8000 + (id % 16) * 8;
    for (unsigned i = 0; i < block.size(); ++i) spu::ram()[(at + i) & spu::kRamMask] = block[i];
    auto &voice = spu::g_cores[(id >> 1) & 1].voices[id % 24];
    voice = {};
    voice.next = at; voice.s1 = initial.recent; voice.s2 = initial.older;
    voice.lsax = 0x1234; voice.lsax_written = (id & 8) != 0;
    const unsigned half = (id >> 2) & 1;
    spu::decode_block(voice, voice.buffer + half * 28);
    fixture::check(std::equal(expected.begin(), expected.end(), voice.buffer + half * 28) &&
                   voice.s1 == expected_history.recent && voice.s2 == expected_history.older,
                   "actual voice consumes host PCM, including wrapped encoded blocks");
    const unsigned flags = block[0] >> 8;
    const unsigned loop = (flags & 4) && !voice.lsax_written ? at : 0x1234;
    fixture::check(voice.block[half] == at && spu::block_end(voice)[half] == bool(flags & 1) &&
                   voice.lsax == loop && voice.next == ((flags & 1) ? loop : ((at + 8) & spu::kRamMask)),
                   "loop/end metadata and explicit LSAX ownership remain in the voice adapter");
}

int decode() {
    spu::reset();
    unsigned id = 0;
    for (unsigned filter = 0; filter < 16; ++filter)
        for (unsigned shift = 0; shift < 16; ++shift)
            for (const auto history : {codec::History{}, codec::History{32767, -32768},
                                       codec::History{-32768, 32767}, codec::History{12345, -23456}}) {
                const unsigned header = ((id % 8) << 8) | (filter << 4) | shift;
                compare(id++, header, history);
            }
    compare(id++, 0x744, {std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::min()});
    compare(id++, 0x744, {std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max()});
    codec::Block block{}; block.fill(0x7777); block[0] = 0;
    codec::Samples pcm{}; codec::History history{};
    codec::decode(block, history, pcm);
    fixture::check(std::all_of(pcm.begin(), pcm.end(), [](auto sample) { return sample == 28672; }), "filter-zero positive known vector");
    block.fill(0x8888); block[0] = 0; history = {};
    codec::decode(block, history, pcm);
    fixture::check(std::all_of(pcm.begin(), pcm.end(), [](auto sample) { return sample == -32768; }), "filter-zero negative known vector");
    std::printf("native ADPCM contract: %u/%u passed\n", fixture::checks - fixture::failed, fixture::checks);
    return fixture::failed ? 1 : 0;
}

void host_spans() {
    std::uint8_t left[550], right[550];
    for (unsigned i = 0; i < 550; ++i) { left[i] = std::uint8_t(i * 27 + 193); right[i] = std::uint8_t(i * 19 + 67); }
    for (unsigned offset = 0; offset < 16; ++offset) {
        for (unsigned frames : {0u, 1u, 7u, 8u, 9u, 31u, 255u, 256u, 257u}) {
            std::int16_t output[260][2];
            for (auto &sample : output) sample[0] = sample[1] = 1234;
            ps2::audio::native_pcm::interleave(left + offset, right + 15 - offset, frames, output);
            bool equal = true;
            for (unsigned n = 0; n < 260; ++n) {
                std::int16_t expected[2] = {1234, 1234};
                if (n < frames) {
                    std::memcpy(&expected[0], left + offset + n * 2, 2);
                    std::memcpy(&expected[1], right + 15 - offset + n * 2, 2);
                }
                equal &= output[n][0] == expected[0] && output[n][1] == expected[1];
            }
            fixture::check(equal, "native planar conversion preserves all bits, unaligned sources and untouched tail");
        }
    }
}
void noise_resume() {
    // Run a core with no noise consumer alongside an audible reference, then
    // enable a consumer after arbitrary clock changes and compare every sample.
    spu::Core audible, quiet;
    constexpr auto level = spu::kNoiseLevel >> 1, timer = spu::kNoiseTimer >> 1;
    std::int16_t expected[spu::kBatch], resumed[spu::kBatch];
    bool exact = true;
    for (unsigned clock = 0; clock < 64; ++clock) {
        const int reload = 0x20000 >> (clock >> 2);
        for (int initial : {-3 * reload, -1, 0, 1, 128, 224, reload - 1, reload, reload + 1}) {
            quiet.regs[level] = audible.regs[level] = 0x8631;
            quiet.regs[timer] = audible.regs[timer] = static_cast<std::uint16_t>(initial);
            quiet.regs[timer + 1] = audible.regs[timer + 1] = static_cast<std::uint32_t>(initial) >> 16;
            for (unsigned batch = 0; batch < 17; ++batch) {
                quiet.attr = audible.attr = static_cast<std::uint16_t>(((clock + batch / 3) % 64) << 8);
                spu::run_noise(audible, expected);
                const bool listen = (batch % 3) == 2;
                spu::run_noise(quiet, listen ? resumed : nullptr);
                exact &= std::equal(audible.regs + level, audible.regs + timer + 2, quiet.regs + level);
                if (listen) exact &= std::equal(std::begin(expected), std::end(expected), resumed);
            }
        }
    }
    fixture::check(exact, "silent noise clocks preserve every register and resume with identical PCM at every rate");
}

void refill(unsigned id) {
    spu::reset();
    constexpr unsigned reads[] = {0, 1, 255, 257, 509};
    constexpr unsigned counts[] = {0, 1, 63, 256};
    constexpr unsigned lengths[] = {1, 7, 8, 31, 255, 256};
    const unsigned core = id & 1;
    auto &k = spu::g_cores[core];
    k.input_read = reads[(id / 2) % 5]; k.input_count = counts[(id / 10) % 4];
    const auto old_count = k.input_count;
    const auto frames = lengths[(id / 7) % 6];
    const unsigned address = id & 4 ? ps2::iop::kRamSize - 1 - id % 11 : 0x10001 + id % 16;
    for (unsigned n = 0; n < spu::kInputFrames; ++n) {
        k.input[n][0] = std::int16_t(n * 97); k.input[n][1] = std::int16_t(n * 193);
        spu::ram()[spu::kInputBase[core] + n] = 0xd17e;
        spu::ram()[spu::kInputBase[core] + 512 + n] = 0xb93f;
    }
    const auto before = k;
    std::array<std::array<std::int16_t, 2>, 512> expected{};
    std::array<std::uint16_t, 1024> expected_ram{};
    for (unsigned i = 0; i < 512; ++i) expected[i] = {k.input[i][0], k.input[i][1]};
    std::copy_n(spu::ram() + spu::kInputBase[core], 1024, expected_ram.begin());
    for (unsigned n = 0; n < frames; ++n) {
        const unsigned slot = (k.input_read + k.input_count + n) % 512;
        for (unsigned channel = 0; channel < 2; ++channel) {
            std::uint8_t bytes[2];
            for (unsigned byte = 0; byte < 2; ++byte)
                bytes[byte] = *ps2::iop::ram_ptr(address + channel * frames * 2 + n * 2 + byte);
            std::memcpy(&expected[slot][channel], bytes, 2);
            std::memcpy(&expected_ram[channel * 512 + slot], bytes, 2);
        }
    }
    k.transfers.push_back({0x80000000u | address, frames * 4, -1});
    spu::feed_input(core);
    bool equal = true;
    for (unsigned n = 0; n < 512; ++n) equal &= k.input[n][0] == expected[n][0] && k.input[n][1] == expected[n][1];
    fixture::check(equal, "actual ADMA refill publishes exact stereo PCM across ring boundaries");
    fixture::check(std::equal(expected_ram.begin(), expected_ram.end(), spu::ram() + spu::kInputBase[core]),
                   "compatibility planar RAM receives only the owned samples");
    fixture::check(k.input_read == before.input_read && k.input_count == old_count + frames && k.transfers.empty(),
                   "refill preserves cursor and atomically publishes count/completion ownership");
}

int pcm() {
    for (unsigned i = 0; i < ps2::iop::kRamSize; ++i) ps2::iop::g_ram[i] = std::uint8_t(i * 53 + (i >> 7));
    host_spans();
    noise_resume();
    for (unsigned id = 0; id < 120; ++id) refill(id);
    std::printf("native PCM refill contract: %u/%u passed\n", fixture::checks - fixture::failed, fixture::checks);
    return fixture::failed ? 1 : 0;
}
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const std::string_view mode = argv[1];
    if (mode == "decode") return decode();
    if (mode == "pcm") return pcm();
    return 2;
}
