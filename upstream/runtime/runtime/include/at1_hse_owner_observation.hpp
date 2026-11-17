#pragma once
#include "at1_hse_owner_hooks.hpp"
// Read-only source-owner observations. The caller must preserve its existing
// validation order. Copies do not validate, pin or extend an actor lifetime.
namespace ps2::at1_hse_owner_observation {
namespace owner=at1_hse_owner_hooks;
struct Draw {
 owner::Ticket actor{};std::uint32_t owner_address{};
 std::uint64_t completed_sequence{};bool admitted{};
};
inline bool enabled()noexcept{return owner::is_enabled();}
inline Draw draw()noexcept{const auto pending=owner::pending_draw();return {pending.actor,pending.owner,owner::session.completed_sequence(),pending.admitted};}
inline bool owns(owner::Ticket ticket)noexcept{return owner::session.owns(ticket);}
inline owner::Ticket current(std::uint32_t address)noexcept{return owner::session.current(address);}
inline bool receipt(owner::Receipt&out)noexcept{
 return owner::session.peek(out); // Non-consuming; owner::take remains consuming.
}
}
