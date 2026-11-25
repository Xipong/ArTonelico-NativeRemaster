// No game data: CDVD model-name ABI and the remaining i.LINK register stub.
// Optical-disc layer parsing has been removed from PLAYER.
#include "iop/hw.hpp"
#include "iop/kernel.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
namespace iop = ps2::iop;
namespace kernel = ps2::iop::kernel;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}

// ---- a synthetic IOP module importing cdvdman #10, #64, #84 and #8 (as in tests/cdvd_sc_rc.cpp) ----

constexpr std::uint32_t kStack = 0x18400, kName = 0x18200, kStatus = 0x18300;

std::vector<std::uint8_t> module() {
    std::vector<std::uint8_t> elf(0x1A0);
    const auto set = [&](std::size_t at, auto value) { std::memcpy(elf.data() + at, &value, sizeof value); };
    std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
    set(16, std::uint16_t{0xFF80}); set(18, std::uint16_t{8}); set(20, 1u);
    set(28, 52u); set(40, std::uint16_t{52}); set(42, std::uint16_t{32}); set(44, std::uint16_t{2});
    set(52, 0x70000080u); set(56, 0x80u);
    set(84, 1u); set(88, 0x100u); set(100, 0xA0u); set(104, 0xA0u);
    set(0x84, 0x80u); set(0x8C, 0xA0u);
    set(0x100, 0x41E00000u); set(0x108, 0x101u);
    std::memcpy(elf.data() + 0x10C, "cdvdman", 7);
    const std::uint32_t indexes[] = {10, 64, 84, 8};
    for (int i = 0; i < 4; ++i) { set(0x114 + 8 * i, 0x03E00008u); set(0x118 + 8 * i, 0x24000000u | indexes[i]); }
    set(0x134, 0u); set(0x138, 0u);
    set(0x180, 0x03E00008u);
    return elf;
}

std::uint32_t g_base = 0;

std::uint32_t call(std::uint32_t offset, std::uint32_t a0, std::uint32_t a1 = 0, std::uint32_t a2 = 0) {
    iop::Cpu c{};
    c.r[4] = a0; c.r[5] = a1; c.r[6] = a2; c.r[29] = kStack; c.r[31] = 0x1000;
    iop::call_hle(c, iop::ram32(g_base + offset) & 0x03FFFFFFu);
    return c.r[2];
}

// ---- i.LINK registers ----
namespace hw = ps2::iop::hw;
constexpr std::uint32_t kIlink = 0x1F808400u;
std::uint32_t reg(std::uint32_t offset) { return hw::read(kIlink + offset, 4); }
void set_reg(std::uint32_t offset, std::uint32_t v) { hw::write(kIlink + offset, v, 4); }
}

int main() {
    iop::reset();
    ps2::iop::hw::reset();
    const int id = iop::load_module_buffer(module(), "driver.irx", "");
    check(id > 0, "synthetic IOP module loads");
    if (id <= 0) return 1;
    g_base = kernel::modules().at(id).base;
    iop::run(8192);
    check(iop::ram32(g_base + 0x14) >> 26 == iop::kHleOpcode && iop::ram32(g_base + 0x2C) >> 26 == iop::kHleOpcode, "the imports link to HLE");
    // 2. sceCdRM: a model name in 16 bytes, status 0, returns 1
    std::memset(iop::ram_ptr(kName), 0xEE, 16);
    iop::set_ram32(kStatus, 0x7777);
    check(call(0x1C, kName, kStatus) == 1, "sceCdRM returns 1");
    check(std::memcmp(iop::ram_ptr(kName), "SCPH-", 5) == 0, "the name starts with SCPH-");
    check(iop::ram_ptr(kName)[15] == 0, "the name ends inside its 16 bytes");
    check(iop::ram32(kStatus) == 0, "the status is 0");
    check(call(0x2C, 0) == 0, "sceCdGetError still answers (no error)");

    // 3. i.LINK: the start-up of Unreal Tournament's PSX2ILI, as its log shows it, then what an iLinkman-style driver does next
    set_reg(0x24, 0); set_reg(0x2C, 0); set_reg(0x34, 0);
    check(reg(0x00) == 0, "NodeID reads 0");
    set_reg(0x7C, 1);
    check((reg(0x10) & 0x8) == 0, "ctrl2: no SOK while the link is off");
    set_reg(0x10, 0x2);
    check((reg(0x10) & 0xA) == 0xA, "ctrl2: LPSEn written, SOK (clock stable) reads set");
    set_reg(0x08, 0x03000000u | 0x800u);
    check(reg(0x08) == 0x800u, "ctrl0: the transmitter and receiver resets are done at once, other bits stay");
    set_reg(0x20, 0xFFFFFFFFu);
    check(reg(0x20) == 0, "intr0: writing 1s clears, it does not set");
    set_reg(0x14, (3u << 24) | 0x80000000u);
    check((reg(0x14) & 0xC0000000u) == 0, "PHYAccess: the read is done at once");
    check(((reg(0x14) >> 8) & 0xF) == 3 && (reg(0x14) & 0xFF) == 0, "PHYAccess: register 3 comes back, value 0");
    check((reg(0x20) & 0x40000000u) != 0, "intr0: PhyRRx is set after the PHY read");
    set_reg(0x20, 0x40000000u);
    check((reg(0x20) & 0x40000000u) == 0, "intr0: PhyRRx clears when written as 1");
    set_reg(0x14, (4u << 24) | (0x55u << 16) | 0x40000000u);
    check((reg(0x14) & 0xC0000000u) == 0, "PHYAccess: a write is done at once");
    set_reg(0x7C, 0x40);
    check(reg(0x7C) == 0x40, "other registers keep what was written");

    if (failed) { std::fprintf(stderr, "%d check(s) failed\n", failed); return 1; }
    std::puts("sceCdRM and i.LINK: ok");
    return 0;
}
