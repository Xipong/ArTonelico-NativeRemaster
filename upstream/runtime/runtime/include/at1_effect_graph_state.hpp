#pragma once

#include "at1_effect_graph_cut.hpp"
#include "ps2/state.hpp"

namespace ps2::at1_effect_graph_cut {
// A checkpoint owns the already-rendered graph and this exact suspended
// source continuation. It must not replay the graph after restoring pixels.
// Native host pointers and the old renderer layout are never serialized.
struct Snapshot {
    bool active{};
    std::uint32_t root_sp{},owner{};
    std::uint64_t caller{};
    std::int32_t guest{-1};
    std::uint32_t next_pc{},next_sp{};
    std::uint64_t next_ra{};
    std::uint32_t route{},return_pc{};
};
inline Snapshot snapshot(const Cpu &c) {
    const auto &p=detail::continuation;
    // A new source batch can commit only after its author returns. The
    // ordered checkpoint fence already published a pending canonical prefix.
    // Only an old save whose scratch writer had been removed needs a cut.
    if(!p.legacy_cut)return {};
    if(p.cpu!=&c || detail::synchronous() || !p.next_pc)
        throw std::runtime_error("Native effect checkpoint is outside its source boundary");
    return {true,p.root_sp,p.owner,p.caller,p.guest,p.next_pc,p.next_sp,p.next_ra,
        unsigned(p.route),p.return_pc};
}
// Invoke after CPU/RAM and native render resources have restored.
// The ordinary before_dispatch still verifies guest, PC, SP and RA before
// the saved ownership can elide any remaining source geometry.
inline void restore(const Snapshot &s,Cpu &c) {
    cancel();
    if(!s.active)return;
    const auto route=static_cast<detail::Route>(s.route);
    const bool return_valid=route==detail::Route::plain ? s.return_pc==0x17f190 || s.return_pc==0x17f214 :
        route==detail::Route::layered ? s.return_pc==0x17f234 :
        route==detail::Route::mode5 ? s.return_pc==0x17f1a8 : s.return_pc==0x17f24c;
    if(detail::synchronous() || s.route<=unsigned(detail::Route::none) || s.route>unsigned(detail::Route::layered) ||
       !s.root_sp || (s.root_sp&15u) || s.root_sp>kRamSize-16 || !s.owner || (s.owner&7u) ||
       s.owner>kRamSize-264 || (s.caller!=0x1db8e8 && s.caller!=0x130448) ||
       s.guest<0 || !s.next_pc || s.next_pc>=kRamSize || !s.next_sp || (s.next_sp&15u) ||
       s.next_sp>kRamSize || !return_valid || detail::saved_at(s.root_sp,8)!=s.caller)
        throw std::runtime_error("Native effect checkpoint lost its source continuation");
    // g_cpu may currently hold a handler or another scheduled guest. The
    // suspended owner's registers live in the restored kernel thread table;
    // before_dispatch authenticates them when that exact guest resumes.
    detail::continuation={&c,s.root_sp,s.owner,s.caller,s.guest,s.next_pc,s.next_sp,s.next_ra};
    detail::continuation.legacy_cut=true;
    detail::continuation.route=route;
    detail::continuation.return_pc=s.return_pc;
}
inline void checkpoint(state::Stream &s,Cpu &cpu) {
    auto effect=s.saving() ? snapshot(cpu) : Snapshot{};
    s.tag("effect-continuation");
    s.pod(effect.active);s.pod(effect.root_sp);s.pod(effect.owner);s.pod(effect.caller);s.pod(effect.guest);
    s.pod(effect.next_pc);s.pod(effect.next_sp);s.pod(effect.next_ra);s.pod(effect.route);s.pod(effect.return_pc);
    if(s.loading())restore(effect,cpu);
}
} // namespace ps2::at1_effect_graph_cut
