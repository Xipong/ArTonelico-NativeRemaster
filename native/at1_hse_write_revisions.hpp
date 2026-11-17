#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
namespace at1::hse_write_revisions {
// Single EE-thread, observed-store history only. Not exclusive writer ownership.
// No production wiring or default activation; all bypassing writers remain unknown.
struct Stamp {std::uint64_t epoch{},revision{};std::uint32_t slot{};};
class Ledger {
 struct Range {std::uint32_t begin{},end{};std::uint64_t revision{};};
 std::array<Range,64> ranges_{};std::size_t count_{};std::uint64_t epoch_{};bool active_{},exhausted_{};
 static constexpr std::uint32_t ram=32u<<20;
public:
 bool begin() noexcept {
  active_=false;count_=0;
  if(exhausted_||epoch_==std::numeric_limits<std::uint64_t>::max()){exhausted_=true;return false;}
  ++epoch_;active_=true;return true;
 }
 void cancel() noexcept {active_=false;count_=0;}
 // A completed append records a snapshot AFTER its expected source writes.
 bool watch(std::uint32_t address,std::size_t bytes,Stamp&out) noexcept {
  if(!active_||!bytes||bytes>8192||address>=ram||bytes>ram-address||count_==ranges_.size()){cancel();return false;}
  auto slot=static_cast<std::uint32_t>(count_++);ranges_[slot]={address,address+static_cast<std::uint32_t>(bytes),1};out={epoch_,1,slot};return true;
 }
 void written(std::uint32_t address,unsigned bytes) noexcept {
  if(!active_||!bytes)return;
  // Match memory.cpp physical(), then its RAM-mirror mask. Scratch/MMIO are not RAM.
  auto p=address;
  if(address>=0x80000000u&&address<0xc0000000u)p=address&0x1fffffffu;
  else if((address>>28)==2u||(address>>28)==3u)p=address&0x0fffffffu;
  if(p>=0x10000000u)return;
  const auto at=p&(ram-1);
  // Crossing the backing allocation is not a valid bounded EE store.
  if(bytes>ram-at){cancel();return;}
  const auto end=at+bytes;
  for(std::size_t i=0;i<count_;++i){auto&r=ranges_[i];if(at<r.end&&r.begin<end){
   if(r.revision==std::numeric_limits<std::uint64_t>::max()){exhausted_=true;cancel();return;}++r.revision;
  }}
 }
 bool unchanged(Stamp s)const noexcept {return active_&&s.epoch==epoch_&&s.slot<count_&&s.revision==ranges_[s.slot].revision;}
};
}
