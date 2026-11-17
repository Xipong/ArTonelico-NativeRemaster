#pragma once
#include "at1_hse_owner_epoch.hpp"
// Owned observation-session state, independent of CPU, guest memory and source
// signatures. Receipt is a copied value with an actor Ticket. The Ticket still
// names observed source identity, not a native scene/resource allocation.
namespace at1::hse_actor_session {
template<class Receipt,std::size_t Capacity=64> struct Session {
 hse_owner_epoch::Ledger<Capacity> ledger;
 Receipt retained{};
 std::uint64_t draw_sequence{};
 bool have_receipt{};
 using Ticket=hse_owner_epoch::Ticket;
 void clear_ownership()noexcept{ledger.clear();}
 void discard_receipt()noexcept{have_receipt=false;}
 Ticket begin_reset(std::uint32_t address)noexcept{return ledger.begin_reset(address);}
 bool complete_reset(Ticket ticket)noexcept{return ledger.complete_reset(ticket);}
 void retire(std::uint32_t address)noexcept{ledger.retire(address);}
 Ticket current(std::uint32_t address)const noexcept{return ledger.current(address);}
 bool owns(Ticket ticket)const noexcept{return ledger.owns(ticket);}
 std::uint64_t completed_sequence()const noexcept{return draw_sequence;}
 bool has_receipt()const noexcept{return have_receipt;}
 bool can_publish()const noexcept{return draw_sequence!=std::numeric_limits<std::uint64_t>::max();}
 bool publish(Receipt value)noexcept{
  if(!can_publish())return false;
  value.draw_sequence=++draw_sequence;retained=value;have_receipt=true;return true;
 }
 bool peek(Receipt&out)const noexcept{
  if(!have_receipt)return false;
  out=retained;return true;
 }
 void invalidate()noexcept{clear_ownership();discard_receipt();}
 bool take(Receipt&out)noexcept{
  if(!have_receipt)return false;
  have_receipt=false;
  if(!ledger.owns(retained.actor))return false;
  out=retained;return true;
 }
};
}
