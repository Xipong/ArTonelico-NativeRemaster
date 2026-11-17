#pragma once
#include "at1_hse_owner_epoch.hpp"
#include <type_traits>
// Owned observation-session state, independent of CPU, guest memory and source
// signatures. Receipt is copied data, not a native scene/resource allocation.
namespace at1::hse_actor_session {
namespace detail {
template<class Counter> bool advance(Counter&sequence)noexcept{
 static_assert(std::is_integral_v<Counter>&&std::is_unsigned_v<Counter>&&!std::is_same_v<Counter,bool>);
 if(sequence==std::numeric_limits<Counter>::max())return false;
 ++sequence;return true;
}
}
template<class Receipt,std::size_t Capacity=64> class Session {
 hse_owner_epoch::Ledger<Capacity> ledger_;
 Receipt retained_{};
 std::uint64_t sequence_{};
 bool available_{};
public:
 using Ticket=hse_owner_epoch::Ticket;
 struct Observation {Receipt retained{};std::uint64_t completed_sequence{};bool available{};};
 Observation observe()const noexcept{return {retained_,sequence_,available_};}
 void clear_ownership()noexcept{ledger_.clear();}
 void discard_receipt()noexcept{available_=false;}
 Ticket begin_reset(std::uint32_t address)noexcept{return ledger_.begin_reset(address);}
 bool complete_reset(Ticket ticket)noexcept{return ledger_.complete_reset(ticket);}
 void retire(std::uint32_t address)noexcept{ledger_.retire(address);}
 Ticket current(std::uint32_t address)const noexcept{return ledger_.current(address);}
 bool owns(Ticket ticket)const noexcept{return ledger_.owns(ticket);}
 std::uint64_t completed_sequence()const noexcept{return sequence_;}
 bool has_receipt()const noexcept{return available_;}
 bool can_publish()const noexcept{return sequence_!=std::numeric_limits<std::uint64_t>::max();}
 bool publish(Receipt value)noexcept{
  if(!detail::advance(sequence_))return false;
  value.draw_sequence=sequence_;retained_=value;available_=true;return true;
 }
 bool peek(Receipt&out)const noexcept{
  if(!available_)return false;
  out=retained_;return true;
 }
 void invalidate()noexcept{clear_ownership();discard_receipt();}
 bool take(Receipt&out)noexcept{
  if(!available_)return false;
  available_=false;
  if(!ledger_.owns(retained_.actor))return false;
  out=retained_;return true;
 }
};
}
