#pragma once
// Data boundary for the pinned AT1 owner layout. No CPU, hook state, scheduling,
// guest writes, lifecycle decisions or presentation permission live here.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
// Preserve the existing public type identity while relocating its definition.
namespace ps2::at1_hse_owner_hooks {
struct Inputs {
 std::uint64_t flags{};
 std::uint32_t transform_address{},resource_address{};
 std::array<std::uint32_t,3> position{};
 std::array<std::uint32_t,4> offset{};
 std::uint16_t cel{},timer{};
 std::uint8_t alpha{},style{};
 friend bool operator==(const Inputs&,const Inputs&)=default;
};
}
namespace at1::hse_owner_layout {
struct Layout {
 static constexpr std::uint32_t owner_bytes=1916,actor_offset=16,actor_reset_bytes=160;
 static constexpr std::uint32_t alternate_a=176,alternate_b=180,flags=184;
 static constexpr std::uint32_t alpha=135,style=230,transform=256,resource=24;
 static constexpr std::uint32_t cel=142,timer=144,position=1904;
 static constexpr std::uint32_t transform_bytes=48,transform_vector=32;
 static constexpr std::uint32_t output_x=28,output_y=30,output_z=32;
 static constexpr std::uint64_t drawable_flag=1ull<<48;
};
using Inputs=ps2::at1_hse_owner_hooks::Inputs;
struct MemoryView {
 const std::uint8_t* data{};
 std::size_t size{};
 bool contains(std::uint32_t address,std::size_t bytes)const noexcept {
  return data&&address<=size&&bytes<=size-address;
 }
 template<class T>T read(std::uint32_t address)const noexcept {
  T value{};if(contains(address,sizeof(T)))std::memcpy(&value,data+address,sizeof(T));return value;
 }
};
// Preserve the original decoder's order, bounds and output-on-failure behavior.
// This validates a source data shape, NOT a live actor/resource allocation.
inline bool read_inputs(MemoryView memory,std::uint32_t owner,Inputs&out)noexcept {
 if(!owner||(owner&15)||!memory.contains(owner,Layout::owner_bytes))return false;
 const auto flags=memory.read<std::uint64_t>(owner+Layout::flags);
 if(!(flags&Layout::drawable_flag)||std::uint32_t(flags)||memory.read<std::uint32_t>(owner+Layout::alternate_a)||memory.read<std::uint32_t>(owner+Layout::alternate_b))return false;
 Inputs value;value.flags=flags;value.alpha=memory.read<std::uint8_t>(owner+Layout::alpha);if(!value.alpha)return false;
 value.style=memory.read<std::uint8_t>(owner+Layout::style);value.transform_address=memory.read<std::uint32_t>(owner+Layout::transform);
 value.resource_address=memory.read<std::uint32_t>(owner+Layout::resource);if(!value.resource_address||!memory.contains(value.resource_address,8))return false;value.cel=memory.read<std::uint16_t>(owner+Layout::cel);value.timer=memory.read<std::uint16_t>(owner+Layout::timer);
 for(unsigned i=0;i<3;++i)value.position[i]=memory.read<std::uint32_t>(owner+Layout::position+i*4);
 if(value.transform_address){if((value.transform_address&15)||!memory.contains(value.transform_address,Layout::transform_bytes))return false;for(unsigned i=0;i<4;++i)value.offset[i]=memory.read<std::uint32_t>(value.transform_address+Layout::transform_vector+i*4);}
 out=value;return true;
}
inline std::array<std::uint32_t,3> read_output(MemoryView memory,std::uint32_t owner)noexcept {
 return {memory.read<std::uint16_t>(owner+Layout::output_x),memory.read<std::uint16_t>(owner+Layout::output_y),memory.read<std::uint32_t>(owner+Layout::output_z)};
}
}
