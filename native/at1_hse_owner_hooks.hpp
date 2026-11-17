#pragma once
// Dormant source provenance, NOT scene ownership or presentation permission.
// Configure only before/after EE execution. All operations are single-producer;
// take() returns values, never a reference into RAM or mutable retained storage.
#include "at1_hse_actor_session.hpp"
#include "at1_hse_owner_layout.hpp"
#include "at1_hse_source_signatures.hpp"
#include "at1_hse_register_bridge.hpp"
#include "at1_hse_source_calls.hpp"
#include <array>
#include <cstring>
namespace ps2::at1_hse_owner_hooks {
namespace registers=at1_hse_register_bridge;
namespace calls=at1::hse_source_calls;
using Ticket=at1::hse_owner_epoch::Ticket;
using OwnerLayout=at1::hse_owner_layout::Layout;
struct Receipt {
 Ticket actor{};std::uint32_t owner_address{};
 Inputs inputs{};std::array<std::uint32_t,3> output_xyz{};
 std::uint64_t draw_sequence{}; // observed call sequence, NEVER a simulation tick
};
inline at1::hse_actor_session::Session<Receipt> session;
struct Reset {Ticket ticket{};std::uint32_t sp{};std::uint64_t ra{};};
struct Draw {std::uint32_t owner{},sp{};std::uint64_t ra{};Ticket actor{};Inputs inputs{};bool admitted{};};
// Source-adapter state only: RAM is borrowed, and pending calls carry source
// stack/return identities. Owned generation/receipt storage stays in Session.
struct SourceState {
 const std::uint8_t* ram=nullptr;
 std::size_t ram_bytes{};
 bool enabled=false;
 Reset reset{};
 Draw draw{};
};
inline SourceState source_state;
// Compatibility names retain the one adapter instance and existing callbacks.
// They are not independent context configuration or a public lifetime API.
inline auto& ram=source_state.ram;
inline auto& ram_bytes=source_state.ram_bytes;
inline auto& enabled=source_state.enabled;
inline auto& reset=source_state.reset;
inline auto& draw=source_state.draw;
inline at1::hse_owner_layout::MemoryView memory()noexcept{return {ram,ram_bytes};}
inline bool range(std::uint32_t address,std::size_t bytes)noexcept{return memory().contains(address,bytes);}
template<class T> inline T read(std::uint32_t address)noexcept{return memory().read<T>(address);}
inline bool source_matches()noexcept{
 return at1::hse_source_signatures::matches(memory(),at1::hse_source_signatures::owner_spans);
 // Bounded live drift check; build requires complete SHA bindings.
}
inline void invalidate()noexcept{enabled=false;session.clear_ownership();reset={};draw={};session.discard_receipt();}
inline bool valid()noexcept{if(!enabled)return false;if(!source_matches()){invalidate();return false;}return true;}
inline bool configure(const std::uint8_t* memory,std::size_t size,bool on=false)noexcept{
 invalidate();ram=memory;ram_bytes=size;
 if(!on)return true;
 if(size!=32u*1024u*1024u||!source_matches())return false;
 enabled=true;return true;
}
inline bool inputs(std::uint32_t owner,Inputs&out)noexcept{return at1::hse_owner_layout::read_inputs(memory(),owner,out);}

inline void reset_begin(const Cpu&c)noexcept{
 if(!valid())return;
 if(reset.ticket.address){invalidate();return;}
 reset={};draw={};session.discard_receipt();
 const auto source=registers::reset(c);const auto address=source.actor;if(!calls::reset_entry(memory(),source))return;
 reset={session.begin_reset(address),source.stack_pointer,source.return_address};
}
inline void reset_complete(const Cpu&c)noexcept{
 if(!valid())return;
 const auto pending=reset;reset={};const auto source=registers::reset(c);
 if(calls::reset_return(source,pending.ticket.address,pending.sp,pending.ra))session.complete_reset(pending.ticket);
 else if(pending.ticket.address)session.retire(pending.ticket.address);
}
inline void draw_begin(const Cpu&c)noexcept{
 if(!valid())return;
 if(draw.owner||reset.ticket.address){invalidate();return;}
 draw={};session.discard_receipt();
 const auto source=registers::owner_entry(c);const auto owner=source.owner,sp=source.stack_pointer;
 if(!calls::draw_entry(memory(),source))return;
 draw={owner,sp,source.return_address,session.current(owner+OwnerLayout::actor_offset),{},false};
}
inline void draw_admit(const Cpu&c)noexcept{
 if(!valid())return;
 const auto source=registers::owner_phase(c);
 if(!draw.owner||draw.admitted||!calls::draw_phase(source,draw.owner,draw.sp)||!session.owns(draw.actor)||!inputs(draw.owner,draw.inputs)){draw={};return;}
 draw.admitted=true;
}
inline void draw_complete(const Cpu&c)noexcept{
 if(!valid())return;
 session.discard_receipt();const auto pending=draw;draw={};Inputs current;const auto source=registers::owner_phase(c);
 if(!pending.admitted||!calls::draw_return(memory(),source,pending.owner,pending.sp,pending.ra)||!session.owns(pending.actor)||!inputs(pending.owner,current)||current!=pending.inputs)return;
 if(!session.can_publish()){invalidate();return;}
 session.publish({pending.actor,pending.owner,current,at1::hse_owner_layout::read_output(memory(),pending.owner),0});
}
inline void draw_abort(const Cpu&)noexcept{if(!valid())return;draw={};}
inline bool take(Receipt&out)noexcept{
 if(!valid())return false;
 return session.take(out);
}
}
