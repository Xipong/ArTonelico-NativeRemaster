#pragma once
#include "at1_hse_owner_layout.hpp"
#include "at1_hse_hook_contexts.hpp"
// Pinned source-call validation. No lifecycle changes, CPU access or native
// scene permission. Caller retains its original short-circuit ordering.
namespace at1::hse_source_calls {
using Memory=hse_owner_layout::MemoryView;
using Layout=hse_owner_layout::Layout;
inline constexpr std::uint32_t frame_bytes=32,saved_return_offset=8,draw_return_site=0x1db7f0;
inline bool reset_entry(Memory memory,hse_hook_contexts::ResetCall call)noexcept{
 return call.actor&&!(call.actor&15)&&memory.contains(call.actor,Layout::actor_reset_bytes);
}
inline bool reset_return(hse_hook_contexts::ResetCall call,std::uint32_t actor,std::uint32_t sp,std::uint64_t ra)noexcept{
 return actor==call.actor&&sp==call.stack_pointer&&ra==call.return_address;
}
inline bool draw_entry(Memory memory,hse_hook_contexts::OwnerEntry call)noexcept{
 return call.owner&&!(call.owner&15)&&memory.contains(call.owner,Layout::owner_bytes)&&call.stack_pointer>=frame_bytes&&!(call.stack_pointer&15)&&memory.contains(call.stack_pointer-frame_bytes,frame_bytes);
}
inline bool draw_phase(hse_hook_contexts::OwnerPhase call,std::uint32_t owner,std::uint32_t entry_sp)noexcept{
 return call.owner==owner&&call.stack_pointer==entry_sp-frame_bytes;
}
inline bool draw_return(Memory memory,hse_hook_contexts::OwnerPhase call,std::uint32_t owner,std::uint32_t entry_sp,std::uint64_t ra)noexcept{
 return draw_phase(call,owner,entry_sp)&&call.return_site==draw_return_site&&memory.read<std::uint64_t>(entry_sp-saved_return_offset)==ra;
}
}
