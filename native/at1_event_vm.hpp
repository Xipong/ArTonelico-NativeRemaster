#pragma once

#include <cstdint>

namespace at1::event { struct LabelIndex; struct Program; }
namespace ps2 { struct Cpu; }
namespace ps2::state { class Stream; }
namespace ps2::at1_event_vm {
enum class OverlayLayer : std::uint8_t;
void substitute_variables(Cpu &);
void link_labels(Cpu &);
const ::at1::event::Program &campaign_execution(std::uint32_t context, std::uint32_t address, bool secondary);
bool embedded_execution(std::uint32_t address, ::at1::event::Program &);
void run(Cpu &, std::uint32_t entry, std::uint32_t depth);
void actor_motion_pending(Cpu &);
void begin_context(std::uint32_t context);
void end_context(std::uint32_t context);
void publish_labels(std::uint32_t context, const ::at1::event::LabelIndex &);
std::uint32_t label_target(std::uint32_t context, std::uint32_t label);
void set_branch_selector(std::uint32_t context, std::uint32_t value);
std::uint32_t branch_selector(std::uint32_t context);
void snap_overlay(std::uint32_t context, OverlayLayer layer, std::uint32_t value);
void start_overlay(Cpu &, std::uint32_t context, OverlayLayer layer, bool colored);
void apply_overlay(Cpu &, std::uint32_t context, OverlayLayer layer);
void set_field_mode(bool busy);
void discard_thread(int id);
void reset();
void state(state::Stream &);
}
