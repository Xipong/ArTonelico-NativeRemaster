// EE data DMA completes before SIF dispatch drops an unhandled command.
#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "ps2/memory.hpp"

#include <cstdio>
#include <cstring>

namespace {
namespace iop = ps2::iop;
namespace sif = ps2::sif;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}

constexpr std::uint32_t kCid = 0x80000004u;
constexpr std::uint32_t kPacket = 0x00120000, kData = 0x00120100, kList = 0x00121000;  // EE memory: packet, its data, the DMA list
constexpr std::uint32_t kIopDest = 0x00030000;                                          // where the data goes in IOP memory
constexpr std::uint32_t kDataSize = 64;

// The EE sends command `cid` with kDataSize bytes of data for kIopDest, the two transfers ps2sdk's _SifSendCmd hands sceSifSetDma.
void ee_send(std::uint32_t cid, std::uint32_t fill) {
    std::memset(ps2::g_ram + kPacket, 0, 16);
    ps2::st32(kPacket, 16u | (kDataSize << 8)); ps2::st32(kPacket + 4, kIopDest); ps2::st32(kPacket + 8, cid); ps2::st32(kPacket + 12, 0);
    for (std::uint32_t i = 0; i < kDataSize; i += 4) ps2::st32(kData + i, fill + i);
    ps2::st32(kList, kData); ps2::st32(kList + 4, kIopDest); ps2::st32(kList + 8, kDataSize); ps2::st32(kList + 12, 0);
    ps2::st32(kList + 16, kPacket); ps2::st32(kList + 20, sif::get_reg(2)); ps2::st32(kList + 24, 16); ps2::st32(kList + 28, 0x44);
    check(sif::set_dma(kList, 2) != 0, "sceSifSetDma takes the two transfers");
}

bool data_arrived(std::uint32_t fill) {
    for (std::uint32_t i = 0; i < kDataSize; i += 4)
        if (iop::ram32(kIopDest + i) != fill + i) return false;
    return true;
}
}

int main() {
    iop::reset();
    iop::run(8192);

    // No module handles 0x80000004: the data lands, the packet is dropped and counted, nothing else happens.
    const std::uint64_t before = sif::unhandled_commands(kCid);
    ee_send(kCid, 0x11110000u);
    check(data_arrived(0x11110000u), "the data sent with an unhandled command is in IOP memory");
    check(sif::unhandled_commands(kCid) == before + 1, "the unhandled command is counted");
    for (int i = 0; i < 100; ++i) ee_send(kCid, 0x22220000u + static_cast<std::uint32_t>(i) * 0x100u);
    check(data_arrived(0x22220000u + 99u * 0x100u), "every later data transfer lands too");
    check(sif::unhandled_commands(kCid) == before + 101, "every unhandled command is counted (the log says it once)");
    iop::run(8192);

    std::printf("SIF command with no handler: %d failed\n", failed);
    return failed ? 1 : 0;
}
