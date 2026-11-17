#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
// Diagnostic evidence only. Binding inputs must ultimately come from qualified
// source/resource/pool observers; this class itself grants no source authority.
namespace at1::model_aux {
struct Range {std::uint32_t base{},size{};};
struct Identity {std::uint32_t object{},model{};std::uint64_t resource{},pool{};bool operator==(const Identity&)const=default;};
struct Ticket {Identity owner;std::uint64_t generation;};
struct Receipt {Identity owner;std::uint64_t generation;std::array<Range,5> allocations;};
class Ledger {
public:
 bool bind(std::uint32_t first,Range pool,std::uint64_t epoch)noexcept {
  clear();if(!epoch||!valid({first,4*608})||!valid(pool)||overlap({first,4*608},pool))return false;
  first_=first;pool_=pool;epoch_=epoch;return true;
 }
 std::optional<Ticket> begin(Identity id)noexcept {
  auto*s=slot(id.object);if(!s)return {};*s={};
  if(!id.resource||id.pool!=epoch_||!valid({id.model,17456})||overlap({id.model,17456},pool_)||overlap({id.model,17456},{first_,4*608})||serial_==UINT64_MAX)return {};
  for(const auto&o:slots_)if(&o!=s&&o.phase!=Phase::empty){
   if(overlap({id.model,17456},{o.receipt.owner.model,17456}))return {};
   for(auto a:o.receipt.allocations)if(a.size&&overlap({id.model,17456},a))return {};
  }
  s->receipt.owner=id;s->receipt.generation=++serial_;s->phase=Phase::collecting;return Ticket{id,s->receipt.generation};
 }
 bool allocation(Ticket ticket,std::uint32_t return_pc,std::uint32_t alignment,Range a)noexcept {
  auto*s=matching(ticket);if(!s)return false;
  constexpr std::array<std::uint32_t,5> pcs{0x150c48,0x150fa8,0x150fc0,0x151080,0x1510b0};
  constexpr std::array<std::uint32_t,5> sizes{0x3b30,0x10,0x10,0xea0,0x4e0};
  if(s->phase!=Phase::collecting||s->count>=5||return_pc!=pcs[s->count]||alignment!=16||a.base%16||a.size!=sizes[s->count]||!valid(a)||overlap(a,pool_)||overlap(a,{first_,4*608})){*s={};return false;}
  for(const auto&o:slots_)if(o.phase!=Phase::empty){
   if(overlap(a,{o.receipt.owner.model,17456})){*s={};return false;}
   for(auto b:o.receipt.allocations)if(b.size&&overlap(a,b)){*s={};return false;}
  }
  s->receipt.allocations[s->count++]=a;return true;
 }
 bool complete(Ticket ticket,std::span<const std::uint8_t> ram)noexcept {
  auto*s=matching(ticket);if(!s)return false;
  if(s->phase!=Phase::collecting||s->count!=5||!layout(s->receipt,ram)){*s={};return false;}
  s->phase=Phase::ready;return true;
 }
 std::optional<Receipt> lookup(Identity id,std::span<const std::uint8_t> ram)const noexcept {
  const auto*s=slot(id.object);if(!s||s->phase!=Phase::ready||!(s->receipt.owner==id)||id.pool!=epoch_||!layout(s->receipt,ram))return {};return s->receipt;
 }
 void retire(std::uint32_t object)noexcept {if(auto*s=slot(object))*s={};}
 void freed(std::uint32_t base)noexcept {
  if(pool_.size&&contains(pool_,base)){clear();return;}
  for(auto&s:slots_){bool reject=s.phase==Phase::collecting;
   if(s.phase!=Phase::empty){reject|=contains({s.receipt.owner.model,17456},base);for(auto a:s.receipt.allocations)reject|=a.size&&contains(a,base);}
   if(reject)s={};
  }
 }
 void clear()noexcept {slots_={};first_=0;pool_={};epoch_=0;}
private:
 enum class Phase{empty,collecting,ready};struct Slot{Receipt receipt{};unsigned count{};Phase phase=Phase::empty;};
 static bool valid(Range a)noexcept{return a.base>=16&&a.size&&a.base<=(32u<<20)&&a.size<=(32u<<20)-a.base;}
 static bool contains(Range a,std::uint32_t p)noexcept{return p>=a.base&&p-a.base<a.size;}
 static bool overlap(Range a,Range b)noexcept{return std::uint64_t(a.base)<std::uint64_t(b.base)+b.size&&std::uint64_t(b.base)<std::uint64_t(a.base)+a.size;}
 static std::uint32_t word(std::span<const std::uint8_t> r,std::uint32_t p)noexcept {std::uint32_t v{};if(p<=r.size()&&4<=r.size()-p)std::memcpy(&v,r.data()+p,4);return v;}
 static bool layout(const Receipt&e,std::span<const std::uint8_t>r)noexcept{
  if(r.size()!=(32u<<20))return false;const auto o=e.owner.object,m=e.owner.model;const auto&a=e.allocations;
  return word(r,o+76)==m&&word(r,o+88)==1&&word(r,o+96)==1&&word(r,o+100)==m+0x240&&word(r,o+104)==a[0].base&&word(r,o+128)==1&&word(r,o+132)==a[1].base&&word(r,o+136)==a[2].base&&word(r,a[1].base)==a[3].base&&word(r,a[2].base)==a[4].base;
 }
 const Slot*slot(std::uint32_t o)const noexcept {if(!epoch_||o<first_||(o-first_)%608||(o-first_)/608>=4)return nullptr;return &slots_[(o-first_)/608];}
 Slot*slot(std::uint32_t o)noexcept{return const_cast<Slot*>(static_cast<const Ledger*>(this)->slot(o));}
 Slot*matching(Ticket ticket)noexcept{const auto id=ticket.owner;auto*s=slot(id.object);return s&&s->phase!=Phase::empty&&ticket.generation&&s->receipt.generation==ticket.generation&&s->receipt.owner==id&&id.pool==epoch_?s:nullptr;}
 std::array<Slot,4>slots_{};std::uint32_t first_{};Range pool_{};std::uint64_t epoch_{},serial_{};
};
}
