#include "vu_micro.hpp"

#include "vif.hpp"
#include "ee/hw.hpp"
#include "ps2/system.hpp"
#include "ps2/state.hpp"
#include "ps2/vu_executor.hpp"

namespace ps2::vu {

namespace {

Executor<0> first{g_cpu.vu0, g_vu0_code, g_vu0_mem, halted, frame_count};

}

Vu0Regs &regs() { return g_cpu.vu0; }
std::uint32_t tpc() { return g_cpu.vu0.tpc; }

void code_changed() { first.code_changed(); }
void code_changed(std::uint32_t pages) { first.code_changed(pages); }

void run(std::uint32_t address) { first.run(address, vif::itop(0)); }

}

namespace ps2 {

void vcallms(Cpu &, std::uint32_t address) { vu::run(address); }

}

namespace ps2::vu {

void state(ps2::state::Stream &s) {
    s.tag("vu0");
    s.bytes(g_vu0_code, sizeof g_vu0_code);
    s.bytes(g_vu0_mem, sizeof g_vu0_mem);
    if (s.loading()) code_changed();
}

}
