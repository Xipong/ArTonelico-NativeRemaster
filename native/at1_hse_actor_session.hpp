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
 void invalidate()noexcept{ledger.clear();have_receipt=false;}
 bool take(Receipt&out)noexcept{
  if(!have_receipt)return false;
  have_receipt=false;
  if(!ledger.owns(retained.actor))return false;
  out=retained;return true;
 }
};
}
