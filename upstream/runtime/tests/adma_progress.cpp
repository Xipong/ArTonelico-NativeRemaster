// Imported/adapted from exoteric33/ps2-native-recomp 82b8f2f8.
// MIT Copyright (c) 2026 Samir Nuri, exoteric33; see ../LICENSE.
// CRI uses DMA bank completion and the resulting samples, not the physical
// address of each sub-block. Test both cores through the final stereo sink.
// Build: ninja ps2admaprogresstest, run build/.../ps2admaprogresstest (prints "adma progress: 0 failed").
#include "iop/iop_hw.hpp"
#include "iop/iop.hpp"
#include "iop/spu2.hpp"

#include <cstdio>
#include <vector>

namespace {
namespace iop = ps2::iop;
namespace hw = ps2::iop::hw;
namespace spu2 = ps2::iop::spu2;

int failed = 0;
void check(bool ok, const char *message, unsigned got) {
    if (!ok) {
        ++failed;
        std::fprintf(stderr, "FAIL: %s (got 0x%X)\n", message, got);
    }
}

constexpr std::uint32_t kSpu2 = 0x1F900000u;
constexpr std::uint32_t kMadr4 = 0x1F8010C0u, kBcr4 = 0x1F8010C4u, kChcr4 = 0x1F8010C8u, kDicr = 0x1F8010F4u;
constexpr std::uint64_t kSampleEeCycles = 294'912'000 / 48'000;  // one stereo sample of the chip in EE cycles
constexpr std::uint32_t kBuffer = 0x20000;
std::vector<std::int16_t> pcm;

void reg(std::uint32_t offset, std::uint32_t value) { spu2::write(kSpu2 + offset, value, 2); }
void run_samples(unsigned n) { iop::run(n * kSampleEeCycles); }

// One 1 KiB refill consists of a 256-frame left plane followed by right.
// Verify each half, the onset and the two successive Q15 gain stages.
void check_pcm(unsigned halves) {
    unsigned first = 0;
    while (first < pcm.size() && pcm[first] == 0) ++first;
    check(first <= 512 && first % 2 == 0, "starts at next half boundary", first);
    if (pcm.size() < first + halves * 512) {
        check(false, "truncated playback", pcm.size());
        return;
    }
    for (unsigned i = 0; i < halves * 512; ++i) {
        const int sample = 256 * (2 * (i / 512) + 1 + (i & 1)) + ((i / 2) % 256);
        const int expected = ((sample * 32767 >> 15) * 32766) >> 15;
        if (pcm[first + i] != expected) {
            check(false, "stereo PCM mismatch at sample", i);
            return;
        }
    }
    for (unsigned i = first + halves * 512; i < pcm.size(); ++i)
        if (pcm[i]) { check(false, "unexpected audio beyond owned halves", i); return; }
}
}

int main() {
    iop::reset();
    spu2::set_sink([](const std::int16_t *data, std::size_t frames) {
        pcm.insert(pcm.end(), data, data + frames * 2);
    });
    // a recognisable stream: 4096 bytes, each 1 KiB piece 512 bytes left then 512 bytes right; the value says which piece and side
    std::uint16_t *data = reinterpret_cast<std::uint16_t *>(iop::g_ram + kBuffer);
    for (unsigned i = 0; i < 2048; ++i) data[i] = static_cast<std::uint16_t>(0x100 * (i / 256 + 1) + i % 256);
    reg(0x19A, 0x8000);  // core 0 on
    reg(0x1B0, 1);       // ADMA on for core 0
    // libsd's block transfer: 16-word blocks, 64 of them (4096 bytes), from the IOP to the chip, start
    hw::write(kBcr4, (64u << 16) | 16u, 4);
    hw::write(kMadr4, kBuffer, 4);
    hw::write(kChcr4, 0x01000201u, 4);

    run_samples(704);
    check(hw::read(kChcr4, 4) & 0x01000000u, "DMA stays active until the last refill", hw::read(kChcr4, 4));
    run_samples(96);
    check(!(hw::read(kChcr4, 4) & 0x01000000u), "completion when the final half is queued", hw::read(kChcr4, 4));
    check(hw::read(kDicr, 4) & (1u << 28), "channel 4 raised its done flag", hw::read(kDicr, 4));
    run_samples(544);
    check_pcm(4);

    const auto *ram = spu2::ram();
    // a plain upload (ADMA off) still goes in at once and finishes
    reg(0x1B0, 0);
    reg(0x1A8, 0);
    reg(0x1AA, 0x8000);  // transfer start address 0x8000 (in halfwords)
    hw::write(kBcr4, (4u << 16) | 16u, 4);
    hw::write(kMadr4, kBuffer, 4);
    hw::write(kChcr4, 0x01000201u, 4);
    run_samples(8);
    check(ram[0x8000] == 0x100 && ram[0x8000 + 127] == 0x17F, "a plain upload copies its data at once", ram[0x8000 + 127]);
    check((hw::read(kChcr4, 4) & 0x01000000u) == 0, "a plain upload finishes", hw::read(kChcr4, 4));

    // Stop CORE1 while a final bank is outstanding. Already owned
    // samples drain, the pending fourth half never reaches the sink.
    iop::reset();
    pcm.clear();
    data = reinterpret_cast<std::uint16_t *>(iop::g_ram + kBuffer);
    for (unsigned i = 0; i < 2048; ++i) data[i] = static_cast<std::uint16_t>(0x100 * (i / 256 + 1) + i % 256);
    constexpr std::uint32_t madr7 = 0x1F801500u, bcr7 = madr7 + 4, chcr7 = madr7 + 8;
    reg(0x400 + 0x1B0, 2);
    hw::write(bcr7, (64u << 16) | 16u, 4);
    hw::write(madr7, kBuffer, 4);
    hw::write(chcr7, 0x01000201u, 4);
    run_samples(512);
    check(hw::read(chcr7, 4) & 0x01000000u, "core 1 has a bank pending", hw::read(chcr7, 4));
    hw::write(chcr7, 0, 4);
    run_samples(1024);
    check_pcm(3);
    check(!(hw::read(0x1F801574u, 4) & (1u << 24)), "stopped core 1 cannot signal completion", hw::read(0x1F801574u, 4));

    std::printf("adma progress: %d failed\n", failed);
    return failed ? 1 : 0;
}
