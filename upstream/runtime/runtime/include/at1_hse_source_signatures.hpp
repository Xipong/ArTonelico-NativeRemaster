#pragma once
#include "at1_hse_owner_layout.hpp"
#include <span>
// Legacy input validation only. No actor state, caching, CPU dependency or
// permission to modify source execution is implied by a matching signature.
namespace at1::hse_source_signatures {
struct Span {std::uint32_t address{},bytes{},hash{};};
inline constexpr Span owner_spans[]={{0x125c00,0x138,0x08bd8e27},{0x1db6e8,0x118,0x337f1081}};
inline constexpr Span dma_spans[]={{0x126328,0xbf0,0x63ab8137},{0x10694c,0xc0,0xdd1e9500}};
inline bool matches(hse_owner_layout::MemoryView memory,std::span<const Span> spans)noexcept{
 for(const auto&s:spans){
  if(!memory.contains(s.address,s.bytes))return false;
  std::uint32_t hash=2166136261u;
  for(std::uint32_t i=0;i<s.bytes;++i)hash=(hash^memory.data[s.address+i])*16777619u;
  if(hash!=s.hash)return false;
 }
 return true;
}
}
