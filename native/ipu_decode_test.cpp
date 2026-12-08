// Replay the real DMA/IDEC ordering without an ELF, game loop or GPU.
// The caller supplies a private 640x448 IPU bitstream captured from its own
// SLPS-25604 input. No original game data is embedded in this test.
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "dmac.hpp"
#include "ipu/ipu.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

namespace {
constexpr std::uint32_t kCommand = 0x10002000;
constexpr std::uint32_t kChcr = 0x1000B000;
constexpr std::uint32_t kMadr = 0x1000B010;
constexpr std::uint32_t kQwc = 0x1000B020;
constexpr std::uint32_t kOutput = 0x00200000;

void output_dma(std::uint32_t destination, std::uint32_t qwords) {
    ps2::dmac::write(kMadr, destination);
    ps2::dmac::write(kQwc, qwords);
    ps2::dmac::write(kChcr, 0x100);
}

bool require(bool condition, const char *message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s (CHCR=%08X QWC=%u)\n", message,
        ps2::dmac::read(kChcr), ps2::dmac::read(kQwc));
    return condition;
}
}

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) {
        std::fprintf(stderr, "usage: ipu_decode_test PRIVATE_640x448_IPU_BITSTREAM [PRIVATE_STATE_PATH]\n");
        return 64;
    }
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) return 65;
    std::vector<std::uint8_t> stream{std::istreambuf_iterator<char>(input), {}};
    if (stream.empty() || stream.size() % 16) return 65;
    ps2::dmac::reset();
    ps2::ipu::reset();
    ps2::set_budget(ps2::g_cpu, 0);
    std::array<std::uint8_t, 16> matrix;
    matrix.fill(16);
    for (std::uint32_t command : {0x50000000u, 0x58000000u}) {
        for (int i = 0; i != 4; ++i) ps2::ipu::write_fifo(matrix.data());
        ps2::ipu::write32(kCommand, command);
    }
    ps2::ipu::write32(kCommand, 0);
    for (std::size_t i = 0; i < stream.size(); i += 16)
        ps2::ipu::write_fifo(stream.data() + i);
    ps2::ipu::write32(kCommand, 0x40000000);
    ps2::ipu::write32(kCommand, 0x40000008);
    // The original routine first primes the full-frame count (16-bit QWC),
    // then configures <=1023-macroblock chunks after issuing IDEC.
    output_dma(kOutput, 71680u & 0xFFFFu);
    ps2::ipu::write32(kCommand, 0x10010000);
    if (!require(ps2::dmac::read(kQwc) == 6144,
                 "IDEC register write must not synchronously consume the primed DMA")) return 2;
    output_dma(kOutput, 1023u * 64u);
    if (argc == 3) {
        if (!require(ps2::save_state(argv[2]), "save a pending IDEC command")) return 7;
        ps2::ipu::reset();
        ps2::dmac::reset();
        if (!require(ps2::load_state(argv[2]), "restore pending IDEC and its scheduled callback")) return 8;
        if (!require(ps2::dmac::read(kQwc) == 1023u * 64u,
                     "restore the exact pending DMA count")) return 9;
    }
    ps2::g_cpu.budget -= 64;
    ps2::preempt(ps2::g_cpu);
    if (!require((ps2::dmac::read(kChcr) & 0x100) == 0 && ps2::dmac::read(kQwc) == 0,
                 "first 1023-macroblock transfer must complete")) return 3;
    output_dma(kOutput + 1023u * 1024u, 97u * 64u);
    if (!require((ps2::dmac::read(kChcr) & 0x100) == 0 && ps2::dmac::read(kQwc) == 0,
                 "remaining 97 macroblocks must not starve")) return 4;
    if (!require((ps2::ipu::read32(0x10002004) & 0x80000000u) == 0,
                 "IDEC must finish after its real output is consumed")) return 5;
    const auto begin = ps2::ram_access_range(kOutput, 640u * 448u * 4u);
    if (!require(std::any_of(begin, begin + 640u * 448u * 4u, [](auto v) { return v != 0; }),
                 "the decoder must write actual image data")) return 6;
    std::puts("PASS: deferred IDEC and complete 1023+97-macroblock DMA, no forced completion");
    return 0;
}
