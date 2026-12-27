// Exercise the SLPS-25604 boot handshake with an installed module image.
#include "installed_disc_fixture.hpp"
#include "iop/kernel.hpp"
#include "iop/sif.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {
namespace iop = ps2::iop;
namespace sif = ps2::sif;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}

constexpr std::uint32_t kSifInit = 0x10000, kCmdInit = 0x20000, kBootEnd = 0x40000, kAll = kSifInit | kCmdInit | kBootEnd;
constexpr std::uint32_t kPacket = 0x00120000, kList = 0x00121000;

// The EE sends one 104-byte reset command with `arg` as its text, and the register writes around it, in ps2sdk's order.
void ee_iop_reset(const char *arg) {
    std::memset(ps2::g_ram + kPacket, 0, 104);
    const std::uint32_t arglen = static_cast<std::uint32_t>(std::strlen(arg));
    ps2::st32(kPacket, 104); ps2::st32(kPacket + 8, 0x80000003u); ps2::st32(kPacket + 16, arglen);
    std::memcpy(ps2::g_ram + kPacket + 24, arg, arglen);
    sif::set_reg(4, kBootEnd);                                   // sceSifSetReg(SIF_REG_SMFLAG, BOOTEND)
    ps2::st32(kList, kPacket); ps2::st32(kList + 4, 0); ps2::st32(kList + 8, 104); ps2::st32(kList + 12, 0);
    sif::set_dma(kList, 1);                                      // to SifGetReg(SIF_SYSREG_SUBADDR) = 0
    sif::set_reg(4, kSifInit);
    sif::set_reg(4, kCmdInit);
}

constexpr char kImage[] = "rom0:UDNL cdrom0:\\MODULES\\IOPRP300.IMG;1";
}

int main() {
    installed_disc_fixture::open();
    iop::reset();
    iop::run(8192);
    check((sif::get_reg(4) & kAll) == kAll, "initial services ready");
    const auto start = iop::kernel::now();
    for (int pass = 0; pass < 2; ++pass) {
        ee_iop_reset(kImage);
        check((sif::get_reg(4) & kAll) == kAll, "installed services ready on the first poll");
        check(iop::kernel::now() == start, "no virtual drive wait");
    }
    bool rejected = false;
    try {
        ee_iop_reset("rom0:UDNL cdrom0:\\MODULES\\MISSING.IMG;1");
    } catch (const std::runtime_error &) { rejected = true; }
    check(rejected, "missing boot image cannot report a successful reboot");

    sif::set_reg(1, kPacket);
    ps2::state::Writer out;
    sif::state(out);
    iop::reset(); // Reinstall host endpoints before restoring their state.
    ps2::state::Reader in(out.out.data(), out.out.size());
    sif::state(in);
    in.require_end();
    check(sif::get_reg(1) == kPacket && (sif::get_reg(4) & kAll) == kAll, "ready state survives restore");

    std::printf("IOP boot flags: %d failed\n", failed);
    return failed ? 1 : 0;
}
