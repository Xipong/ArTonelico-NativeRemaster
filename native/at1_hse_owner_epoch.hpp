#pragma once
// Single EE producer only. Consumers receive value copies through a separately
// synchronized transport. This ledger never authenticates scene/camera state.
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
namespace at1::hse_owner_epoch {
struct Ticket {std::uint32_t address{};std::uint64_t epoch{};friend bool operator==(const Ticket&,const Ticket&)=default;};
template<std::size_t Capacity=64> class Ledger {
 struct Slot {std::uint32_t address{};std::uint64_t epoch{};bool ready{},pending{};};
 std::array<Slot,Capacity> slots_{};
 std::uint64_t serial_{};
 bool exhausted_{};
 Slot* find(std::uint32_t address)noexcept{for(auto&s:slots_)if(s.address==address)return &s;return nullptr;}
public:
 void clear()noexcept{slots_={};} // Preserve monotonic serial across disable/re-enable.
 // A reset attempt retires old ownership BEFORE the source mutates RAM. Failed
 // or interrupted reset is never usable; only its matching completion can seal.
 Ticket begin_reset(std::uint32_t address)noexcept{
  if(!address||exhausted_)return {};
  auto*s=find(address);
  if(s){s->ready=false;s->pending=false;}
  if(serial_==std::numeric_limits<std::uint64_t>::max()){exhausted_=true;for(auto&v:slots_)v.ready=false;return {};}
  const auto epoch=++serial_;
  if(!s)for(auto&v:slots_)if(!v.address){s=&v;break;}
  if(!s)return {}; // Never evict an unrelated still-owned address.
  *s={address,epoch,false,true};return {address,epoch};
 }
 bool complete_reset(Ticket ticket)noexcept{
  auto*s=ticket.address?find(ticket.address):nullptr;
  if(exhausted_||!s||!ticket.epoch||s->epoch!=ticket.epoch||!s->pending||s->ready)return false;
  s->ready=true;s->pending=false;return true;
 }
 Ticket current(std::uint32_t address)const noexcept{
  if(!address||exhausted_)return {};
  for(const auto&s:slots_)if(s.address==address&&s.ready)return {address,s.epoch};
  return {};
 }
 bool owns(Ticket ticket)const noexcept{return ticket.address&&ticket.epoch&&current(ticket.address)==ticket;}
 void retire(std::uint32_t address)noexcept{if(auto*s=find(address)){s->ready=false;s->pending=false;}}
};
}
