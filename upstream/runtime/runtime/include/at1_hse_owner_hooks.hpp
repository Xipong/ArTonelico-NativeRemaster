#pragma once
// Dormant source provenance, NOT scene ownership or presentation permission.
// Configure only before/after EE execution. All operations are single-producer;
// take() returns values, never a reference into RAM or mutable retained storage.
#include "at1_hse_owner_epoch.hpp"
#include "ps2/cpu.hpp"
#include <array>
#include <cstring>
namespace ps2::at1_hse_owner_hooks {
using Ticket=at1::hse_owner_epoch::Ticket;
struct Inputs {
 std::uint64_t flags{};
 std::uint32_t transform_address{},resource_address{};
 std::array<std::uint32_t,3> position{};
 std::array<std::uint32_t,4> offset{};
 std::uint16_t cel{},timer{};
 std::uint8_t alpha{},style{};
 friend bool operator==(const Inputs&,const Inputs&)=default;
};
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
inline bool range(std::uint32_t address,std::size_t bytes)noexcept{return ram&&address<=ram_bytes&&bytes<=ram_bytes-address;}
template<class T> inline T read(std::uint32_t address)noexcept{T value{};if(range(address,sizeof(T)))std::memcpy(&value,ram+address,sizeof(T));return value;}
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
inline bool inputs(std::uint32_t owner,Inputs&out)noexcept{
 if(!owner||(owner&15)||!range(owner,1916))return false;
 const auto flags=read<std::uint64_t>(owner+184);
 if(!(flags&(1ull<<48))||std::uint32_t(flags)||read<std::uint32_t>(owner+176)||read<std::uint32_t>(owner+180))return false;
 Inputs value;value.flags=flags;value.alpha=read<std::uint8_t>(owner+135);if(!value.alpha)return false;
 value.style=read<std::uint8_t>(owner+230);value.transform_address=read<std::uint32_t>(owner+256);
 value.resource_address=read<std::uint32_t>(owner+24);if(!value.resource_address||!range(value.resource_address,8))return false;value.cel=read<std::uint16_t>(owner+142);value.timer=read<std::uint16_t>(owner+144);
 for(unsigned i=0;i<3;++i)value.position[i]=read<std::uint32_t>(owner+1904+i*4);
 if(value.transform_address){if((value.transform_address&15)||!range(value.transform_address,48))return false;for(unsigned i=0;i<4;++i)value.offset[i]=read<std::uint32_t>(value.transform_address+32+i*4);}
 out=value;return true;
}
inline void reset_begin(const Cpu&c)noexcept{
 if(!valid())return;
 if(reset.ticket.address){invalidate();return;}
 reset={};draw={};have_receipt=false;
 const auto address=c.r[4].w[0];if(!address||(address&15)||!range(address,160))return;
 reset={ledger.begin_reset(address),c.r[29].w[0],c.r[31].d[0]};
}
inline void reset_complete(const Cpu&c)noexcept{
 if(!valid())return;
 const auto pending=reset;reset={};
 if(pending.ticket.address==c.r[4].w[0]&&pending.sp==c.r[29].w[0]&&pending.ra==c.r[31].d[0])ledger.complete_reset(pending.ticket);
 else if(pending.ticket.address)ledger.retire(pending.ticket.address);
}
inline void draw_begin(const Cpu&c)noexcept{
 if(!valid())return;
 if(draw.owner||reset.ticket.address){invalidate();return;}
 draw={};have_receipt=false;
 const auto owner=c.r[4].w[0],sp=c.r[29].w[0];
 if(!owner||(owner&15)||!range(owner,1916)||sp<32||(sp&15)||!range(sp-32,32))return;
 draw={owner,sp,c.r[31].d[0],ledger.current(owner+16),{},false};
}
inline void draw_admit(const Cpu&c)noexcept{
 if(!valid())return;
 if(!draw.owner||draw.admitted||c.r[16].w[0]!=draw.owner||c.r[29].w[0]!=draw.sp-32||!ledger.owns(draw.actor)||!inputs(draw.owner,draw.inputs)){draw={};return;}
 draw.admitted=true;
}
inline void draw_complete(const Cpu&c)noexcept{
 if(!valid())return;
 have_receipt=false;const auto pending=draw;draw={};Inputs current;
 if(!pending.admitted||c.r[16].w[0]!=pending.owner||c.r[29].w[0]!=pending.sp-32||c.r[31].w[0]!=0x1db7f0||read<std::uint64_t>(pending.sp-8)!=pending.ra||!ledger.owns(pending.actor)||!inputs(pending.owner,current)||current!=pending.inputs)return;
 if(draw_sequence==std::numeric_limits<std::uint64_t>::max()){invalidate();return;}
 retained={pending.actor,pending.owner,current,{read<std::uint16_t>(pending.owner+28),read<std::uint16_t>(pending.owner+30),read<std::uint32_t>(pending.owner+32)},++draw_sequence};have_receipt=true;
}
inline void draw_abort(const Cpu&)noexcept{if(!valid())return;draw={};}
inline bool take(Receipt&out)noexcept{
 if(!valid()||!have_receipt)return false;have_receipt=false;
 if(!ledger.owns(retained.actor))return false;
 out=retained;return true;
}
}
