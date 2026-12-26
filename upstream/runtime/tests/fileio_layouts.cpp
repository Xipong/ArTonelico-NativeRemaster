// Retail FILEIO RPC publishes payloads and asynchronous replies through the installed file source.
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "iop/sif.hpp"
#include "ps2/disc.hpp"
#include "installed_disc_fixture.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
namespace iop = ps2::iop;
namespace sif = ps2::sif;
namespace disc = ps2::disc;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::printf("FAIL: %s\n", message); }
}

constexpr std::uint32_t kXor = 0xACACACACu, kFileio = 0x80000001u;
constexpr std::uint32_t kArgs = 0x1E00200, kRecv = 0x1E00300, kList = 0x1E00000, kPacket = 0x1E00100, kResult = 0x1E00800, kDest = 0x1E01000;
constexpr std::uint32_t kSentinel = 0xFEEDFEEDu;

std::uint32_t word(std::uint32_t at) { return ps2::ld32(at); }

// One FILEIO call as the EE kernel sends it: the arguments, then the call packet; the answer is read from kRecv.
std::uint32_t ee_call(std::uint32_t method, const std::vector<std::uint8_t> &args) {
    std::memcpy(ps2::g_ram + kArgs, args.data(), args.size());
    ps2::st32(kRecv, kSentinel);
    const std::uint32_t size = static_cast<std::uint32_t>(args.size());
    std::uint32_t packet[14] = {56, 0, 0x8000000Au, 0, 0, 0, 0, 0, method, size, kRecv, 4, 0, kFileio ^ kXor};
    std::memcpy(ps2::g_ram + kPacket, packet, sizeof packet);
    const std::uint32_t list[8] = {kArgs, 0xDEADBEF0u, size, 0, kPacket, 0x0001E000u, sizeof packet, 0};
    std::memcpy(ps2::g_ram + kList, list, sizeof list);
    sif::set_dma(kList, 2);
    return word(kRecv);
}

struct Packet {
    std::vector<std::uint8_t> bytes;
    explicit Packet(std::size_t size) : bytes(size, 0) {}
    Packet &u32(std::size_t at, std::uint32_t v) { std::memcpy(bytes.data() + at, &v, 4); return *this; }
    Packet &text(std::size_t at, const std::string &s) { std::memcpy(bytes.data() + at, s.c_str(), s.size()); return *this; }
};

// The retail layout has a three-word reply header before the request fields.
std::uint32_t file_call(std::uint32_t method, const Packet &p) {
    for (int i = 0; i < 12; ++i) ps2::st32(kResult + 4 * i, kSentinel);
    ee_call(method, p.bytes);
    return word(kResult + 16);   // the answer after the 16-byte header
}

const char kCnf[] = "BOOT2 = cdrom0:\\SLPS_256.04;1\r\nVER = 1.00\r\n";
void open_disc() { installed_disc_fixture::open({}, kCnf); }

std::string dest_text(std::size_t n) { return std::string(reinterpret_cast<const char *>(ps2::g_ram + kDest), n); }

// Start the IOP boot handshake used by the retail title.
void reboot_with_image() {
    constexpr std::uint32_t kReboot = 0x00120000, kRebootList = 0x00121000, kBootEnd = 0x40000;
    const char arg[] = "rom0:UDNL cdrom0:\\MODULES\\IOPRP300.IMG;1";
    std::memset(ps2::g_ram + kReboot, 0, 104);
    ps2::st32(kReboot, 104); ps2::st32(kReboot + 8, 0x80000003u); ps2::st32(kReboot + 16, sizeof arg - 1);
    std::memcpy(ps2::g_ram + kReboot + 24, arg, sizeof arg - 1);
    sif::set_reg(0x80000000u, 0);
    const std::uint32_t to = sif::get_reg(0x80000000u);
    sif::set_reg(4, kBootEnd);
    ps2::st32(kRebootList, kReboot); ps2::st32(kRebootList + 4, to); ps2::st32(kRebootList + 8, 104); ps2::st32(kRebootList + 12, 0);
    sif::set_dma(kRebootList, 1);
    iop::run(4096);
}
}  // namespace

int main() {
    iop::reset();
    open_disc();
    reboot_with_image();

    // The EE registers its result buffer before opening a file.
    check(ee_call(255, Packet(16).u32(0, kResult).bytes) == 0x30303033u, "LOADFILE version from installed module");

    std::uint32_t fd = file_call(0, Packet(276).u32(0, kResult).u32(12, 1).text(20, "rom0:ROMVER"));
    check(fd >= 3 && fd < 64, "open rom0:ROMVER gives a descriptor");
    check(word(kResult + 4) == 0, "the answer names the open call");
    std::memset(ps2::g_ram + kDest, 0, 32);
    check(file_call(2, Packet(24).u32(0, kResult).u32(12, fd).u32(16, kDest).u32(20, 8)) == 8, "read of 8 bytes");
    check(dest_text(8) == "0220JC20", "ROMVER reads back");
    check(file_call(4, Packet(24).u32(0, kResult).u32(12, fd).u32(16, 4).u32(20, 0)) == 4, "lseek");
    check(file_call(1, Packet(16).u32(0, kResult).u32(12, fd)) == 0, "close");
    check(file_call(0, Packet(276).u32(0, kResult).u32(12, 1).text(20, "rom0:NOSUCH")) == 0xFFFFFFFEu, "a missing file is -2");
    const char hello[] = "";
    std::memcpy(ps2::g_ram + kDest, hello, 1);
    check(file_call(3, Packet(24).u32(0, kResult).u32(12, 5).u32(16, kDest).u32(20, 7)) == 7, "write returns the size");
    check(file_call(12, Packet(272).u32(0, kResult).u32(12, kDest).text(16, "cdrom0:\\NOSUCH")) == 0xFFFFFFFEu, "stat of a missing file");

    open_disc();
    fd = file_call(0, Packet(276).u32(0, kResult).u32(12, 1).text(20, "cdrom0:\\SYSTEM.CNF;1"));
    check(fd >= 3 && fd < 64, "the same file opens");
    std::memset(ps2::g_ram + kDest, 0, 32);
    check(file_call(2, Packet(24).u32(0, kResult).u32(12, fd).u32(16, kDest).u32(20, 5)) == 5,
          "installed file read returns its byte count");
    check(dest_text(5) == "BOOT2", "installed file payload reaches EE RAM");
    check(file_call(1, Packet(16).u32(0, kResult).u32(12, fd)) == 0, "retail layout closes the installed file");

    std::printf("FILEIO RPC: %d failed\n", failed);
    return failed ? 1 : 0;
}
