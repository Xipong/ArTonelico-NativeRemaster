#pragma once
// Dormant source provenance, NOT scene ownership or presentation permission.
// Configure only before/after EE execution. All operations are single-producer;
// take() returns values, never a reference into RAM or mutable retained storage.
#include "at1_hse_owner_epoch.hpp"
#include "at1_hse_owner_layout.hpp"
#include "at1_hse_register_bridge.hpp"
#include <array>
#include <cstring>
namespace ps2::at1_hse_owner_hooks {
namespace registers=at1_hse_register_bridge;
using Ticket=at1::hse_owner_epoch::Ticket;
using OwnerLayout=at1::hse_owner_layout::Layout;
struct Receipt {
 Ticket actor{};std::uint32_t owner_address{};
 Inputs inputs{};std::array<std::uint32_t,3> output_xyz{};
 std::uint64_t draw_sequence{}; // observed call sequence, NEVER a simulation tick
};
inline at1::hse_owner_epoch::Ledger<> ledger;
inline const std::uint8_t* ram=nullptr;
inline std::size_t ram_bytes{};
inline bool enabled=false,have_receipt=false;
inline std::uint64_t draw_sequence{};
inline Receipt retained;
struct Reset {Ticket ticket{};std::uint32_t sp{};std::uint64_t ra{};};
inline Reset reset;
struct Draw {std::uint32_t owner{},sp{};std::uint64_t ra{};Ticket actor{};Inputs inputs{};bool admitted{};};
inline Draw draw;
inline at1::hse_owner_layout::MemoryView memory()noexcept{return {ram,ram_bytes};}
inline bool range(std::uint32_t address,std::size_t bytes)noexcept{return memory().contains(address,bytes);}
template<class T> inline T read(std::uint32_t address)noexcept{return memory().read<T>(address);}
inline bool source_matches()noexcept{
 constexpr unsigned spans[][3]={{0x125c00,0x138,0x08bd8e27},{0x1db6e8,0x118,0x337f1081}};
 for(const auto&s:spans){if(!range(s[0],s[1]))return false;std::uint32_t hash=2166136261u;for(unsigned i=0;i<s[1];++i)hash=(hash^ram[s[0]+i])*16777619u;if(hash!=s[2])return false;}
 return true; // bounded live drift check; build requires complete SHA bindings
}
inline void invalidate()noexcept{enabled=false;ledger.clear();reset={};draw={};have_receipt=false;}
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
 reset={};draw={};have_receipt=false;
 const auto source=registers::reset(c);const auto address=source.actor;if(!address||(address&15)||!range(address,OwnerLayout::actor_reset_bytes))return;
 reset={ledger.begin_reset(address),source.stack_pointer,source.return_address};
}
inline void reset_complete(const Cpu&c)noexcept{
 if(!valid())return;
 const auto pending=reset;reset={};const auto source=registers::reset(c);
 if(pending.ticket.address==source.actor&&pending.sp==source.stack_pointer&&pending.ra==source.return_address)ledger.complete_reset(pending.ticket);
 else if(pending.ticket.address)ledger.retire(pending.ticket.address);
}
inline void draw_begin(const Cpu&c)noexcept{
 if(!valid())return;
 if(draw.owner||reset.ticket.address){invalidate();return;}
 draw={};have_receipt=false;
 const auto source=registers::owner_entry(c);const auto owner=source.owner,sp=source.stack_pointer;
 if(!owner||(owner&15)||!range(owner,OwnerLayout::owner_bytes)||sp<32||(sp&15)||!range(sp-32,32))return;
 draw={owner,sp,source.return_address,ledger.current(owner+OwnerLayout::actor_offset),{},false};
}
inline void draw_admit(const Cpu&c)noexcept{
 if(!valid())return;
 const auto source=registers::owner_phase(c);
 if(!draw.owner||draw.admitted||source.owner!=draw.owner||source.stack_pointer!=draw.sp-32||!ledger.owns(draw.actor)||!inputs(draw.owner,draw.inputs)){draw={};return;}
 draw.admitted=true;
}
inline void draw_complete(const Cpu&c)noexcept{
 if(!valid())return;
 have_receipt=false;const auto pending=draw;draw={};Inputs current;const auto source=registers::owner_phase(c);
 if(!pending.admitted||source.owner!=pending.owner||source.stack_pointer!=pending.sp-32||source.return_site!=0x1db7f0||read<std::uint64_t>(pending.sp-8)!=pending.ra||!ledger.owns(pending.actor)||!inputs(pending.owner,current)||current!=pending.inputs)return;
 if(draw_sequence==std::numeric_limits<std::uint64_t>::max()){invalidate();return;}
 retained={pending.actor,pending.owner,current,at1::hse_owner_layout::read_output(memory(),pending.owner),++draw_sequence};have_receipt=true;
}
inline void draw_abort(const Cpu&)noexcept{if(!valid())return;draw={};}
inline bool take(Receipt&out)noexcept{
 if(!valid()||!have_receipt)return false;have_receipt=false;
 if(!ledger.owns(retained.actor))return false;
 out=retained;return true;
}
}
