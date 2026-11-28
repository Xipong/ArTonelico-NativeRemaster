// Actual voice decoder consumer, with an independent scalar block oracle.
#include "iop/spu2.cpp"
#include <array>
#include <limits>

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
}
int main() {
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

