// Actual voice decoder and PCM input ring against independent oracles.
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
void dma_progress(unsigned, std::uint32_t) {}
void raise_interrupt(unsigned) {}
}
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
    voice.next = at; voice.predictor = initial;
    voice.lsax = 0x1234; voice.lsax_written = (id & 8) != 0;
    const unsigned half = (id >> 2) & 1;
    spu::decode_block(voice, half);
    fixture::check(voice.buffer[half] == expected && voice.predictor == expected_history,
                   "actual voice consumes host PCM, including wrapped encoded blocks");
    const unsigned flags = block[0] >> 8;
    const unsigned loop = (flags & 4) && !voice.lsax_written ? at : 0x1234;
    fixture::check(voice.block[half] == at && voice.block_end[half] == bool(flags & 1) &&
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

// The guest can rewrite a transferred word before the mixer consumes it.
// Compare signed Q15 output against a scalar oracle for aligned and unaligned
// groups, short tails and reads that cross the end of the physical planes.
using Ring = std::array<std::array<std::uint16_t, 2>, 512>;
void render(unsigned core, unsigned count, unsigned read, Ring &expected) {
    auto &k = spu::g_cores[core];
    auto *const left = spu::ram() + spu::kInputBase[core];
    if (count) {
        expected[read][0] = left[read] = 0x8000;
        expected[read][1] = left[spu::kInputFrames + read] = 0x7fff;
    }
    constexpr int gain[] = {-32768, 23457};
    k.bvol[0] = std::uint16_t(gain[0]);
    k.bvol[1] = std::uint16_t(gain[1]);
    spu::Routing route{};
    route.input_wet[core] = true;
    bool exact = true;
    do {
        std::int32_t dry[spu::kBatch][2], wet[spu::kBatch][2];
        for (auto &frame : dry) frame[0] = frame[1] = 1234;
        for (auto &frame : wet) frame[0] = frame[1] = -321;
        spu::render_inputs(core, route, dry, wet);
        const unsigned frames = std::min(count, spu::kBatch);
        for (unsigned i = 0; i < spu::kBatch; ++i) {
            for (unsigned channel = 0; channel < 2; ++channel) {
                const int bits = expected[(read + i) % expected.size()][channel];
                const int sample = bits < 32768 ? bits : bits - 65536;
                const int value = i < frames ? (sample * gain[channel]) >> 15 : 0;
                exact &= dry[i][channel] == 1234 + value;
                exact &= wet[i][channel] == -321 + (channel == core ? value : 0);
            }
        }
        count -= frames;
        read = (read + frames) % expected.size();
        exact &= k.input_count == count && k.input_read == read;
    } while (count);
    fixture::check(exact, "physical ADMA planes drive signed dry and wet samples without touching the tail");
}

void refill(unsigned core, unsigned read, unsigned queued, unsigned frames, unsigned address) {
    static_assert(spu::kInputFrames == 512 && spu::kInputBase[0] == 0x2000 && spu::kInputBase[1] == 0x2400);
    spu::reset();
    auto &k = spu::g_cores[core];
    k.input_read = read;
    k.input_count = queued;
    auto *const left = spu::ram() + spu::kInputBase[core];
    auto *const right = left + spu::kInputFrames;
    Ring expected{};
    for (unsigned n = 0; n < expected.size(); ++n) {
        expected[n][0] = left[n] = std::uint16_t(n * 97);
        expected[n][1] = right[n] = std::uint16_t(n * 193);
    }
    // A transfer can end in a partial half. Each piece has its own L/R split.
    for (unsigned first = 0; first < frames; first += 256) {
        const auto length = std::min(256u, frames - first);
        for (unsigned n = 0; n < length; ++n) {
            auto &slot = expected[(read + queued + first + n) % expected.size()];
            for (unsigned channel = 0; channel < 2; ++channel) {
                const unsigned at = address + first * 4 + (channel * length + n) * 2;
                const auto lo = ps2::iop::g_ram[at % ps2::iop::kRamSize];
                const auto hi = ps2::iop::g_ram[(at + 1) % ps2::iop::kRamSize];
                slot[channel] = std::uint16_t(lo | (hi << 8));
            }
        }
    }
    k.transfers.push_back({0x80000000u | address, frames * 4, -1});
    spu::feed_input(core);
    bool equal = true;
    for (unsigned n = 0; n < expected.size(); ++n)
        equal &= left[n] == expected[n][0] && right[n] == expected[n][1];
    fixture::check(equal, "ADMA refill preserves all bits and untouched slots in both physical planes");
    fixture::check(k.input_read == read && k.input_count == queued + frames && k.transfers.empty(),
                   "refill preserves cursor and atomically publishes count/completion ownership");
    render(core, queued + frames, read, expected);
}

int pcm() {
    for (unsigned i = 0; i < ps2::iop::kRamSize; ++i) ps2::iop::g_ram[i] = std::uint8_t(i * 53 + (i >> 7));
    for (unsigned offset = 0; offset < 16; ++offset)
        for (unsigned frames : {0u, 1u, 7u, 8u, 9u, 31u, 255u, 256u, 257u})
            refill(offset & 1, offset, 0, frames, 0x10000 + offset);
    constexpr unsigned reads[] = {0, 1, 255, 257, 509};
    constexpr unsigned counts[] = {0, 1, 63, 256};
    constexpr unsigned lengths[] = {1, 7, 8, 31, 255, 256};
    for (unsigned id = 0; id < 120; ++id) {
        const unsigned address = id & 4 ? ps2::iop::kRamSize - 1 - id % 11 : 0x10001 + id % 16;
        refill(id & 1, reads[(id / 2) % 5], counts[(id / 10) % 4], lengths[(id / 7) % 6], address);
    }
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
