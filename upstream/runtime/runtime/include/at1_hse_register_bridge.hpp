#pragma once
#include "at1_hse_hook_contexts.hpp"
#include "ps2/cpu.hpp"
// The only source-register mapping layer. These helpers copy const CPU values;
// they do not dereference guest addresses or validate/admit an event.
namespace ps2::at1_hse_register_bridge {
namespace event=at1::hse_hook_contexts;
inline event::ResetCall reset(const Cpu&c)noexcept{return {c.r[4].w[0],c.r[29].w[0],c.r[31].d[0]};}
inline event::OwnerEntry owner_entry(const Cpu&c)noexcept{return {c.r[4].w[0],c.r[29].w[0],c.r[31].d[0]};}
inline event::OwnerPhase owner_phase(const Cpu&c)noexcept{return {c.r[16].w[0],c.r[29].w[0],c.r[31].w[0]};}
inline event::AppendCall append(const Cpu&c)noexcept{return {c.r[13].w[0],c.r[16].w[0],c.r[18].w[0],c.r[29].w[0]};}
inline event::FlushCall flush(const Cpu&c)noexcept{return {c.r[4].w[0],c.r[29].w[0],c.r[31].d[0]};}
}
