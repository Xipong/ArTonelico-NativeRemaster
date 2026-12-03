#pragma once

#include <cstdint>

namespace at1::event { struct Program; }
namespace ps2 { struct Cpu; }
namespace ps2::state { class Stream; }
namespace ps2::at1_event_vm {
void substitute_variables(Cpu &);
void link_labels(Cpu &);
const ::at1::event::Program &campaign_execution(std::uint32_t context, std::uint32_t address, bool secondary);
bool embedded_execution(std::uint32_t address, ::at1::event::Program &);
void run(Cpu &, std::uint32_t entry, std::uint32_t depth);
void discard_thread(int id);
void reset();
void state(state::Stream &);
}
