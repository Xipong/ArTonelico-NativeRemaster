#pragma once

#include "ps2/cpu.hpp"
#include "ps2/vu_program.hpp"

#include <cstdint>

namespace ps2::state {
class Stream;
}

namespace ps2::vu {

void state(ps2::state::Stream &s);

void run(std::uint32_t address);
std::uint32_t tpc();
void code_changed();
void code_changed(std::uint32_t pages);
Vu0Regs &regs();

}
