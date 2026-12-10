#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <stdexcept>
#include <string_view>

void register_generated_code();
#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
Options g_options;
void halt(const std::string &) { std::abort(); }
bool preempt(Cpu &) { std::abort(); }
}

int main(int argc, char **argv) {
    using namespace ps2;
    assert(argc == 2);
    const bool trap = std::string_view(argv[1]) == "trap";
    register_generated_code();
    assert(has_code(0x10060) && has_code(0x14010));
    assert(has_code(0x10070) == trap);
    for (unsigned pc : {0x10060u, 0x14010u}) {
        Cpu cpu{};
        cpu.pc = pc;
        cpu.r[31].d[0] = kHandlerReturn;
        cpu.budget = 100;
        dispatch(cpu, 0, 0);
        assert(cpu.pc == kHandlerReturn && cpu.budget == 95 && cpu.r[5].w[0] == 1);
        assert(cpu.r[2].w[0] == (pc == 0x10060 ? 0x11u : 0x22u));
    }
    // Aliases resume an existing operation without introducing a budget check.
    Cpu resumed{};
    resumed.pc = 0x10074;
    resumed.budget = -1;
    resumed.r[31].d[0] = kHandlerReturn;
    dispatch(resumed, 0, 0);
    assert(resumed.pc == kHandlerReturn && resumed.budget == -6);
    assert(resumed.r[5].w[0] == 1 && resumed.r[2].w[0] == 0x11);
    if (trap) {
        Cpu retired{};
        retired.pc = 0x10070;
        try { dispatch(retired, 0, 0); assert(false); }
        catch (const std::runtime_error &) {}
    }
}
